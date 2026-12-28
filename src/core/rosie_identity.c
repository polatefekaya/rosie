/* Pure C17 Decoupled Session-Owner + Turn-Speaker Identity, Co-Presence & 3-Tier Liveness FSM. */
#include "core/rosie_identity.h"

#include "core/rosie_pqc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROSIE_ID_DEFAULT_IDLE_MS     600000LL /* 10 minutes */
#define ROSIE_ID_SHORT_CUE_GRACE_MS  120000LL /* 2 minutes (covers long TTS replies + chained short answers) */
#define ROSIE_ID_CO_OCCUPY_HOLD_MS    90000LL /* 90 seconds */
#define ROSIE_ID_SWITCH_TTL_MS        30000LL /* 30 seconds */
#define ROSIE_ID_TIER2_TTL_MS         45000LL /* 45 seconds */
#define ROSIE_ID_TIER2_MAX_ATTEMPTS       3u

/* ---------- Internal Helpers ---------- */

static void clear_tier2(RosieSessionAuth *a) {
    if (!a) return;
    rosie_secure_zero(a->tier2_code, sizeof(a->tier2_code));
    a->tier2_active     = false;
    a->tier2_expires_ms = 0;
    a->tier2_attempts   = 0u;
    a->tier2_desc[0]    = '\0';
}

static void clear_pending_switch(RosieSessionAuth *a) {
    if (!a) return;
    a->pending_switch_target[0] = '\0';
    a->pending_switch_role      = ROSIE_ROLE_SANDBOX;
    a->pending_switch_ts_ms     = 0;
}

static void seal_session_state(RosieSessionAuth *a) {
    if (!a) return;
    a->session_owner[0]          = '\0';
    a->session_owner_role        = ROSIE_ROLE_SANDBOX;
    a->last_turn_speaker[0]      = '\0';
    a->last_turn_role            = ROSIE_ROLE_SANDBOX;
    a->last_turn_ms              = 0;
    a->consecutive_other_turns   = 0u;
    a->cold_voice_grace_until_ms = 0;
    clear_pending_switch(a);
    clear_tier2(a);
}

static bool is_ascii_word_ch(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static bool lc_contains_word(const char *hay, const char *word) {
    if (!hay || !word || !*word) return false;
    size_t wlen = strlen(word);
    const char *p = hay;
    while ((p = strstr(p, word)) != NULL) {
        bool left_ok  = (p == hay) || !is_ascii_word_ch(p[-1]);
        bool right_ok = (p[wlen] == '\0') || !is_ascii_word_ch(p[wlen]);
        if (left_ok && right_ok) return true;
        p += 1;
    }
    return false;
}

static bool utterance_requests_personal_data(const char *text) {
    if (!text || !*text) return false;
    char *lc = rosie_utf8_tolower(text);
    if (!lc) return false;

    static const char *const k_cues[] = {
        "my notes", "my files", "my profile", "switch to",
        "my memory", "my calendar", "my tasks", "my emails",
        "benim not", "benim dosya", "profilime ge\xc3\xa7", "profilime gec",
        "hesab\xc4\xb1ma ge\xc3\xa7", "hesabima gec"
    };
    bool hit = false;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_cues); i++) {
        if (strstr(lc, k_cues[i]) != NULL) {
            hit = true;
            break;
        }
    }
    free(lc);
    return hit;
}

static bool utterance_confirms_switch(const char *text) {
    if (!text || !*text) return false;
    char *lc = rosie_utf8_tolower(text);
    if (!lc) return false;

    static const char *const k_yes[] = {
        "yes", "yeah", "yep", "sure", "switch",
        "evet", "tamam", "olur"
    };
    bool hit = false;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_yes); i++) {
        if (lc_contains_word(lc, k_yes[i])) {
            hit = true;
            break;
        }
    }
    if (!hit && (strstr(lc, "ge\xc3\xa7") != NULL || strstr(lc, "profilime") != NULL)) {
        hit = true;
    }
    free(lc);
    return hit;
}

static void copy_spk_prefs(const RosieSpkIdResult *spk, RosieTurnOutcome *out) {
    if (!spk || !out) return;
    rosie_strlcpy(out->preferred_lang, spk->preferred_lang, sizeof(out->preferred_lang));
    rosie_strlcpy(out->tts_voice, spk->tts_voice, sizeof(out->tts_voice));
}

static void finalize_outcome(const RosieSessionAuth *a,
                             const RosieTurnInput   *in,
                             RosieTurnOutcome       *out) {
    /* Propagate incognito, Auto-Hush, and panic lock into authz.incognito (fail closed on disk writes). */
    out->authz.incognito = !rosie_privacy_allows_disk_write(&a->privacy);
    /* Honor guest sandbox disable setting: strip all capabilities on sandbox turns. */
    if (!a->allow_guest_sandbox && out->effective_role == ROSIE_ROLE_SANDBOX) {
        out->authz.caps_mask = 0u;
    }
    out->tts_gain = rosie_privacy_tts_gain(&a->privacy,
                                           in->local_hour,
                                           in->mic_rms,
                                           &out->tts_text_only);
    bool waiting_t2 = a->tier2_active || out->needs_cold_voice_confirm;
    out->halo = rosie_privacy_get_halo(&a->privacy, out->effective_role, waiting_t2);
}

/* ---------- Lifecycle & Security Controls ---------- */

void rosie_identity_init(RosieSessionAuth *a, const char *data_dir, bool personal_desktop_mode) {
    if (!a) return;
    memset(a, 0, sizeof(*a));
    if (data_dir) {
        rosie_strlcpy(a->data_dir, data_dir, sizeof(a->data_dir));
    }
    a->idle_lock_ms          = ROSIE_ID_DEFAULT_IDLE_MS;
    a->personal_desktop_mode = personal_desktop_mode;
    a->allow_guest_sandbox   = true;
    rosie_privacy_init(&a->privacy);
}

void rosie_identity_set_meeting_active(RosieSessionAuth *a, bool active) {
    if (!a) return;
    a->meeting_active = active;
    if (active) {
        clear_pending_switch(a);
    }
}

void rosie_identity_set_playback_active(RosieSessionAuth *a, bool active) {
    if (!a) return;
    a->playback_active = active;
}

void rosie_identity_on_screen_lock(RosieSessionAuth *a) {
    seal_session_state(a);
}

void rosie_identity_panic_lock(RosieSessionAuth *a) {
    if (!a) return;
    rosie_privacy_panic_lock(&a->privacy);
    seal_session_state(a);
}

void rosie_identity_revoke(RosieSessionAuth *a, const char *identity_name) {
    if (!a || !identity_name || !*identity_name) return;

    if (a->session_owner[0] && rosie_str_ieq(a->session_owner, identity_name)) {
        seal_session_state(a);
        return;
    }
    if (a->last_turn_speaker[0] && rosie_str_ieq(a->last_turn_speaker, identity_name)) {
        a->last_turn_speaker[0]    = '\0';
        a->last_turn_role          = ROSIE_ROLE_SANDBOX;
        a->consecutive_other_turns = 0u;
    }
    if (a->pending_switch_target[0] && rosie_str_ieq(a->pending_switch_target, identity_name)) {
        clear_pending_switch(a);
    }
}

/* ---------- Core Turn Evaluation State Machine ---------- */

void rosie_identity_eval_turn(RosieSessionAuth     *a,
                              const RosieTurnInput *in,
                              RosieTurnOutcome     *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->turn_role      = ROSIE_ROLE_SANDBOX;
    out->effective_role = ROSIE_ROLE_SANDBOX;
    if (!a || !in) {
        rosie_authz_ctx_init(&out->authz, "sandbox", ROSIE_ROLE_SANDBOX, "");
        return;
    }

    rosie_authz_ctx_init(&out->authz, "sandbox", ROSIE_ROLE_SANDBOX, a->data_dir);

    /* Expire stale Tier-2 challenge and pending switch offers cleanly before evaluating the turn. */
    if (a->tier2_active && in->now_ms >= a->tier2_expires_ms) {
        clear_tier2(a);
    }
    if (a->pending_switch_target[0] != '\0' &&
        (a->pending_switch_ts_ms <= 0 ||
         in->now_ms < a->pending_switch_ts_ms ||
         (in->now_ms - a->pending_switch_ts_ms) > ROSIE_ID_SWITCH_TTL_MS)) {
        clear_pending_switch(a);
    }

    /* 1. Idle TTL check: drop expired session back to sandbox. */
    if (a->session_owner[0] && a->idle_lock_ms > 0 &&
        (in->now_ms - a->last_turn_ms) > a->idle_lock_ms) {
        seal_session_state(a);
    }

    const RosieSpkIdResult *spk = in->spk;
    /* Acoustic echo/playback/overlap/spoof guards apply ONLY to microphone voice turns (`spk != NULL`),
     * never to typed keyboard/CLI chat turns (`spk == NULL`)! */
    bool contaminated = (spk != NULL) &&
                        (in->echo_bleed || a->playback_active || spk->overlap || spk->spoof_suspected);

    /* 3. Echo bleed / playback / overlap / spoof: ignore voice turn strictly as sandbox. */
    if (contaminated) {
        out->bleed_or_playback_ignored = true;
        out->allow_voiceprint_adapt    = false;
        out->should_offer_switch       = false;
        finalize_outcome(a, in, out);
        return;
    }

    /* 2. Panic-locked privacy guard: stay locked in sandbox unless clean HIGH OWNER unlocks. */
    if (a->privacy.locked) {
        bool clean_owner_unlock = !a->meeting_active &&
                                  spk != NULL &&
                                  spk->duration_s >= 1.2f &&
                                  spk->tier == ROSIE_SPK_MATCH_HIGH &&
                                  spk->role == ROSIE_ROLE_OWNER &&
                                  spk->name[0] != '\0';
        if (!clean_owner_unlock) {
            finalize_outcome(a, in, out);
            return;
        }
        a->privacy.locked = false;
    }

    /* Non-voice / typed turn (`spk == NULL`): continue active session owner or stay sandbox. */
    if (!spk) {
        if (a->session_owner[0]) {
            rosie_strlcpy(out->turn_speaker, a->session_owner, sizeof(out->turn_speaker));
            out->turn_role      = a->session_owner_role;
            out->effective_role = a->session_owner_role;
            rosie_authz_ctx_init(&out->authz, a->session_owner, a->session_owner_role, a->data_dir);
            rosie_strlcpy(a->last_turn_speaker, a->session_owner, sizeof(a->last_turn_speaker));
            a->last_turn_role = a->session_owner_role;
            a->last_turn_ms   = in->now_ms;
            if (rosie_privacy_is_co_occupied(&a->privacy, in->now_ms)) {
                out->prefer_silent_display = true;
            }
        }
        finalize_outcome(a, in, out);
        return;
    }

    /* 5. Short cue (< 1.2 s): NEVER switch, elevate, or adapt; inherit active session owner
     *    ONLY when the room is NOT co-occupied, the speaker is NOT a contact (and does not name
     *    a different speaker), the immediately preceding turn belonged to the active session
     *    owner, and within the short-cue grace window (idle-TTL lock already ran at step 1).
     *    Refreshes `last_turn_ms` so chained conversational replies ("Yes."/"No."/"Polat.") stay
     *    attached to the active owner with read-only personal context caps intact, while STILL
     *    stripping all destructive, write, execution, IoT, workflow, desktop-act, and admin caps. */
    if (spk->duration_s < 1.2f) {
        bool spk_name_compatible = (spk->name[0] == '\0') ||
                                   rosie_str_ieq(spk->name, a->session_owner);
        bool can_inherit_short = a->session_owner[0] != '\0' &&
                                 (a->session_owner_role == ROSIE_ROLE_OWNER ||
                                  a->session_owner_role == ROSIE_ROLE_TRUSTED) &&
                                 !rosie_privacy_is_co_occupied(&a->privacy, in->now_ms) &&
                                 spk->role != ROSIE_ROLE_CONTACT &&
                                 spk_name_compatible &&
                                 a->last_turn_role != ROSIE_ROLE_CONTACT &&
                                 a->last_turn_speaker[0] != '\0' &&
                                 rosie_str_ieq(a->last_turn_speaker, a->session_owner) &&
                                 in->now_ms >= a->last_turn_ms &&
                                 (in->now_ms - a->last_turn_ms) <= ROSIE_ID_SHORT_CUE_GRACE_MS;
        if (can_inherit_short) {
            rosie_strlcpy(out->turn_speaker, a->session_owner, sizeof(out->turn_speaker));
            out->turn_role      = a->session_owner_role;
            out->effective_role = a->session_owner_role;
            rosie_authz_ctx_init(&out->authz, a->session_owner, a->session_owner_role, a->data_dir);
            const uint32_t short_cue_strip = ROSIE_CAP_OS_WRITE |
                                             ROSIE_CAP_OS_EXEC |
                                             ROSIE_CAP_TERMINAL |
                                             ROSIE_CAP_DESKTOP_ACT |
                                             ROSIE_CAP_WORKFLOW |
                                             ROSIE_CAP_IOT |
                                             ROSIE_CAP_IOT_CRITICAL |
                                             ROSIE_CAP_ADMIN;
            out->authz.caps_mask &= ~short_cue_strip;
            out->authz.tier2_confirmed = false;
            rosie_strlcpy(a->last_turn_speaker, a->session_owner, sizeof(a->last_turn_speaker));
            a->last_turn_role = a->session_owner_role;
            a->last_turn_ms   = in->now_ms;
        }
        out->allow_voiceprint_adapt = false;
        out->should_offer_switch    = false;
        finalize_outcome(a, in, out);
        return;
    }

    /* 6. HIGH-confidence biometric match. */
    if (spk->tier == ROSIE_SPK_MATCH_HIGH && spk->name[0] != '\0') {
        /* 6a. CONTACT (and SANDBOX) hard isolation: strictly sandbox, zero `everyone`, zero switch. */
        if (spk->role == ROSIE_ROLE_CONTACT || spk->role == ROSIE_ROLE_SANDBOX) {
            rosie_strlcpy(out->turn_speaker, spk->name, sizeof(out->turn_speaker));
            out->turn_role              = spk->role;
            out->effective_role         = ROSIE_ROLE_SANDBOX;
            out->is_co_speaker          = (a->session_owner[0] != '\0');
            out->should_offer_switch    = false;
            out->allow_voiceprint_adapt = false;
            rosie_authz_ctx_init(&out->authz, "sandbox", ROSIE_ROLE_SANDBOX, a->data_dir);
            rosie_privacy_note_other_voice(&a->privacy, in->now_ms, ROSIE_ID_CO_OCCUPY_HOLD_MS);
            rosie_strlcpy(a->last_turn_speaker, spk->name, sizeof(a->last_turn_speaker));
            a->last_turn_role = spk->role;
            finalize_outcome(a, in, out);
            return;
        }

        /* 6b. No active session owner yet -> open session for OWNER or TRUSTED speaker. */
        if (a->session_owner[0] == '\0') {
            rosie_strlcpy(a->session_owner, spk->name, sizeof(a->session_owner));
            a->session_owner_role      = spk->role;
            rosie_strlcpy(a->last_turn_speaker, spk->name, sizeof(a->last_turn_speaker));
            a->last_turn_role          = spk->role;
            a->last_turn_ms            = in->now_ms;
            a->consecutive_other_turns = 0u;
            clear_pending_switch(a);

            rosie_strlcpy(out->turn_speaker, spk->name, sizeof(out->turn_speaker));
            out->turn_role              = spk->role;
            out->effective_role         = spk->role;
            rosie_authz_ctx_init(&out->authz, spk->name, spk->role, a->data_dir);
            out->sfx_cue                = ROSIE_SFX_UNLOCK;
            out->has_sfx                = true;
            out->allow_voiceprint_adapt = (spk->duration_s >= 2.0f && !spk->overlap);
            copy_spk_prefs(spk, out);
            if (rosie_privacy_is_co_occupied(&a->privacy, in->now_ms)) {
                out->prefer_silent_display = true;
            }
            finalize_outcome(a, in, out);
            return;
        }

        /* 6c. Same speaker as active session owner -> full session capabilities. */
        if (rosie_str_ieq(spk->name, a->session_owner)) {
            a->session_owner_role      = spk->role;
            rosie_strlcpy(a->last_turn_speaker, spk->name, sizeof(a->last_turn_speaker));
            a->last_turn_role          = spk->role;
            a->last_turn_ms            = in->now_ms;
            a->consecutive_other_turns = 0u;
            clear_pending_switch(a);

            rosie_strlcpy(out->turn_speaker, spk->name, sizeof(out->turn_speaker));
            out->turn_role              = spk->role;
            out->effective_role         = spk->role;
            rosie_authz_ctx_init(&out->authz, spk->name, spk->role, a->data_dir);
            out->allow_voiceprint_adapt = (spk->duration_s >= 2.0f && !spk->overlap);
            copy_spk_prefs(spk, out);
            if (rosie_privacy_is_co_occupied(&a->privacy, in->now_ms)) {
                out->prefer_silent_display = true;
            }
            finalize_outcome(a, in, out);
            return;
        }

        /* 6d. Different OWNER or TRUSTED speaker while another session is active. */
        /* First check if this speaker is confirming an explicit pending switch offer. */
        if (!a->meeting_active &&
            a->pending_switch_target[0] != '\0' &&
            rosie_str_ieq(spk->name, a->pending_switch_target) &&
            utterance_confirms_switch(in->utterance_text) &&
            rosie_identity_confirm_switch(a, spk->name, in->now_ms)) {
            rosie_strlcpy(out->turn_speaker, spk->name, sizeof(out->turn_speaker));
            out->turn_role              = a->session_owner_role;
            out->effective_role         = a->session_owner_role;
            rosie_authz_ctx_init(&out->authz, spk->name, a->session_owner_role, a->data_dir);
            out->sfx_cue                = ROSIE_SFX_UNLOCK;
            out->has_sfx                = true;
            out->allow_voiceprint_adapt = (spk->duration_s >= 2.0f && !spk->overlap);
            copy_spk_prefs(spk, out);
            if (rosie_privacy_is_co_occupied(&a->privacy, in->now_ms)) {
                out->prefer_silent_display = true;
            }
            finalize_outcome(a, in, out);
            return;
        }

        /* Co-presence turn: keep session_owner alive, downgrade turn authz via co-presence cap. */
        rosie_privacy_note_other_voice(&a->privacy, in->now_ms, ROSIE_ID_CO_OCCUPY_HOLD_MS);
        if (a->last_turn_speaker[0] && rosie_str_ieq(a->last_turn_speaker, spk->name)) {
            a->consecutive_other_turns++;
        } else {
            a->consecutive_other_turns = 1u;
        }
        rosie_strlcpy(a->last_turn_speaker, spk->name, sizeof(a->last_turn_speaker));
        a->last_turn_role = spk->role;

        rosie_strlcpy(out->turn_speaker, spk->name, sizeof(out->turn_speaker));
        out->turn_role = spk->role;
        /* Bind authz identity to the co-speaker (`spk->name`), NEVER `a->session_owner`, so
         * co-speakers can never read or mutate the Owner's private chats or scoped state. */
        rosie_authz_ctx_init(&out->authz, spk->name, a->session_owner_role, a->data_dir);
        rosie_authz_apply_copresence_cap(&out->authz, spk->role);
        out->effective_role         = out->authz.role;
        out->is_co_speaker          = true;
        out->prefer_silent_display  = true;
        out->sfx_cue                = ROSIE_SFX_COSPEAKER;
        out->has_sfx                = true;
        out->allow_voiceprint_adapt = false;
        copy_spk_prefs(spk, out);

        /* 4. Meetings freeze profile switching; outside meetings offer switch after 2 turns or personal cue. */
        if (!a->meeting_active &&
            (a->consecutive_other_turns >= 2u || utterance_requests_personal_data(in->utterance_text))) {
            out->should_offer_switch = true;
            rosie_strlcpy(a->pending_switch_target, spk->name, sizeof(a->pending_switch_target));
            a->pending_switch_role  = spk->role;
            a->pending_switch_ts_ms = in->now_ms;
            snprintf(out->switch_prompt, sizeof(out->switch_prompt),
                     "Hi %.56s \xe2\x80\x94 we're still in %.56s's session. Want me to switch to your profile?",
                     spk->name, a->session_owner);
        }
        finalize_outcome(a, in, out);
        return;
    }

    /* 7. MEDIUM match for OWNER in personal_desktop_mode:
     *    - If the solo owner is ALREADY verified in this active, non-expired, non-locked,
     *      non-co-occupied session (and was the immediately preceding speaker), NEVER demote
     *      them to sandbox mid-conversation! Continue the session cleanly with `adapt=false`.
     *    - Otherwise (cold start, after idle/screen/panic lock, or while co-occupied), honor
     *      explicit cold-voice grace or request calm confirmation. */
    if (spk->tier == ROSIE_SPK_MATCH_MEDIUM &&
        spk->role == ROSIE_ROLE_OWNER &&
        a->personal_desktop_mode &&
        spk->name[0] != '\0') {
        bool active_solo_owner =
            a->session_owner[0] != '\0' &&
            a->session_owner_role == ROSIE_ROLE_OWNER &&
            rosie_str_ieq(a->session_owner, spk->name) &&
            !rosie_privacy_is_co_occupied(&a->privacy, in->now_ms) &&
            a->last_turn_speaker[0] != '\0' &&
            rosie_str_ieq(a->last_turn_speaker, a->session_owner);
        if (active_solo_owner || in->now_ms < a->cold_voice_grace_until_ms) {
            if (a->session_owner[0] == '\0') {
                rosie_strlcpy(a->session_owner, spk->name, sizeof(a->session_owner));
                a->session_owner_role = ROSIE_ROLE_OWNER;
            }
            rosie_strlcpy(a->last_turn_speaker, spk->name, sizeof(a->last_turn_speaker));
            a->last_turn_role          = ROSIE_ROLE_OWNER;
            a->last_turn_ms            = in->now_ms;
            a->consecutive_other_turns = 0u;

            rosie_strlcpy(out->turn_speaker, spk->name, sizeof(out->turn_speaker));
            out->turn_role              = ROSIE_ROLE_OWNER;
            out->effective_role         = ROSIE_ROLE_OWNER;
            rosie_authz_ctx_init(&out->authz, spk->name, ROSIE_ROLE_OWNER, a->data_dir);
            out->allow_voiceprint_adapt = false;
            copy_spk_prefs(spk, out);
            if (rosie_privacy_is_co_occupied(&a->privacy, in->now_ms)) {
                out->prefer_silent_display = true;
            }
        } else {
            rosie_strlcpy(out->turn_speaker, spk->name, sizeof(out->turn_speaker));
            out->turn_role                = ROSIE_ROLE_SANDBOX;
            out->effective_role           = ROSIE_ROLE_SANDBOX;
            out->needs_cold_voice_confirm = true;
            out->sfx_cue                  = ROSIE_SFX_APPROVAL;
            out->has_sfx                  = true;
            out->allow_voiceprint_adapt   = false;
        }
        finalize_outcome(a, in, out);
        return;
    }

    /* 8. Unknown / unmatched speaker (or non-owner MEDIUM): sandbox + 90 s co-occupancy. */
    rosie_privacy_note_other_voice(&a->privacy, in->now_ms, ROSIE_ID_CO_OCCUPY_HOLD_MS);
    out->allow_voiceprint_adapt = false;
    finalize_outcome(a, in, out);
}

/* ---------- Switch Confirmation & Cold-Voice Grace ---------- */

bool rosie_identity_confirm_switch(RosieSessionAuth *a,
                                   const char       *confirmed_by_speaker,
                                   int64_t           now_ms) {
    if (!a || !confirmed_by_speaker || !*confirmed_by_speaker) return false;
    if (a->meeting_active || a->privacy.locked) return false;
    if (a->pending_switch_target[0] == '\0') return false;
    if (a->pending_switch_ts_ms <= 0 ||
        now_ms < a->pending_switch_ts_ms ||
        (now_ms - a->pending_switch_ts_ms) > ROSIE_ID_SWITCH_TTL_MS) {
        clear_pending_switch(a);
        return false;
    }
    if (!rosie_str_ieq(confirmed_by_speaker, a->pending_switch_target)) return false;
    if (a->pending_switch_role != ROSIE_ROLE_OWNER &&
        a->pending_switch_role != ROSIE_ROLE_TRUSTED) {
        return false;
    }

    rosie_strlcpy(a->session_owner, a->pending_switch_target, sizeof(a->session_owner));
    a->session_owner_role        = a->pending_switch_role;
    rosie_strlcpy(a->last_turn_speaker, a->session_owner, sizeof(a->last_turn_speaker));
    a->last_turn_role            = a->session_owner_role;
    a->last_turn_ms              = now_ms;
    a->consecutive_other_turns   = 0u;
    a->cold_voice_grace_until_ms = 0;
    clear_pending_switch(a);
    clear_tier2(a);
    return true;
}

void rosie_identity_grant_cold_voice_grace(RosieSessionAuth *a,
                                           const char       *owner_name,
                                           int64_t           now_ms,
                                           int64_t           duration_ms) {
    if (!a || !owner_name || !*owner_name || duration_ms <= 0) return;
    a->cold_voice_grace_until_ms = now_ms + duration_ms;
    if (a->session_owner[0] == '\0' || rosie_str_ieq(a->session_owner, owner_name)) {
        rosie_strlcpy(a->session_owner, owner_name, sizeof(a->session_owner));
        a->session_owner_role      = ROSIE_ROLE_OWNER;
        rosie_strlcpy(a->last_turn_speaker, owner_name, sizeof(a->last_turn_speaker));
        a->last_turn_role          = ROSIE_ROLE_OWNER;
        a->last_turn_ms            = now_ms;
        a->consecutive_other_turns = 0u;
    }
}

/* ---------- Tier-2 Dynamic 4-Digit Liveness Challenge ---------- */

bool rosie_identity_start_tier2_challenge(RosieSessionAuth *a,
                                          const char       *action_desc,
                                          int64_t           now_ms,
                                          char              code_out[8]) {
    if (code_out) code_out[0] = '\0';
    if (!a || a->privacy.locked || a->meeting_active || a->playback_active) return false;

    /* Unbiased rejection sampling in [0..59999] -> uniform 0000..9999 via CSPRNG. */
    uint16_t raw = 0u;
    bool got = false;
    for (int attempt = 0; attempt < 32; attempt++) {
        uint8_t buf[2] = {0, 0};
        if (!rosie_csprng(buf, sizeof(buf))) {
            clear_tier2(a);
            return false;
        }
        raw = (uint16_t)(((uint16_t)buf[0] << 8) | (uint16_t)buf[1]);
        if (raw < 60000u) {
            got = true;
            break;
        }
    }
    if (!got) {
        clear_tier2(a);
        return false;
    }

    unsigned int pin = (unsigned int)(raw % 10000u);
    snprintf(a->tier2_code, sizeof(a->tier2_code), "%04u", pin);
    a->tier2_active     = true;
    a->tier2_expires_ms = now_ms + ROSIE_ID_TIER2_TTL_MS;
    a->tier2_attempts   = 0u;
    rosie_strlcpy(a->tier2_desc, action_desc ? action_desc : "", sizeof(a->tier2_desc));
    if (code_out) {
        rosie_strlcpy(code_out, a->tier2_code, 8u);
    }
    return true;
}

static char match_spoken_digit_word(const char *tok, bool *is_ambiguous_out) {
    if (is_ambiguous_out) *is_ambiguous_out = false;
    typedef struct {
        const char *word;
        char        digit;
        bool        ambiguous;
    } DigitWord;

    static const DigitWord k_words[] = {
        { "zero",             '0', false },
        { "oh",               '0', true  },
        { "s\xc4\xb1""f\xc4\xb1r", '0', false }, /* sıfır */
        { "sifir",            '0', false },
        { "one",              '1', false },
        { "bir",              '1', true  },
        { "two",              '2', false },
        { "iki",              '2', false },
        { "three",            '3', false },
        { "\xc3\xbc\xc3\xa7", '3', false },      /* üç */
        { "uc",               '3', false },
        { "four",             '4', false },
        { "d\xc3\xb6rt",      '4', false },      /* dört */
        { "dort",             '4', false },
        { "five",             '5', false },
        { "be\xc5\x9f",       '5', false },      /* beş */
        { "bes",              '5', false },
        { "six",              '6', false },
        { "alt\xc4\xb1",      '6', false },      /* altı */
        { "alti",             '6', false },
        { "seven",            '7', false },
        { "yedi",             '7', false },
        { "eight",            '8', false },
        { "sekiz",            '8', false },
        { "nine",             '9', false },
        { "dokuz",            '9', false }
    };

    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_words); i++) {
        if (strcmp(tok, k_words[i].word) == 0) {
            if (is_ambiguous_out) *is_ambiguous_out = k_words[i].ambiguous;
            return k_words[i].digit;
        }
    }
    return '\0';
}

/* Extract ASCII digits and EN/TR spoken digit words into `digits_out[0..cap-1]`.
 * Ambiguous spoken words ("bir", "oh") only map to digits when adjacent to another digit
 * token (numeric context), preventing false matches on phrases like "bir saniye" or "oh no".
 * Returns exact total digit count encountered (may exceed `cap` to reject digit stuffing). */
static size_t extract_challenge_digits(const char *input, char *digits_out, size_t cap) {
    if (!input || !*input) return 0u;
    char *lc = rosie_utf8_tolower(input);
    if (!lc) return 0u;

    enum { TOK_OTHER = 0, TOK_HARD_DIGIT = 1, TOK_AMBIG_DIGIT = 2 };
    typedef struct {
        uint8_t kind;
        char    digits[16];
        size_t  ndigits;
    } ChallengeTok;

    ChallengeTok toks[64];
    size_t ntok = 0u;
    size_t overflow_digits = 0u;
    const char *p = lc;
    char tok[32];

    while (*p) {
        /* Skip non-alphanumeric separators (spaces, hyphens, commas, punctuation). */
        const char *q = p;
        uint32_t cp = rosie_utf8_next(&q);
        if (cp == 0u) break;
        if (!rosie_unichar_is_alnum(cp)) {
            p = q;
            continue;
        }

        /* Collect one contiguous alphanumeric UTF-8 token. */
        size_t tlen = 0u;
        bool has_ascii_digit = false;
        while (*p) {
            const char *next_p = p;
            uint32_t tcp = rosie_utf8_next(&next_p);
            if (tcp == 0u || !rosie_unichar_is_alnum(tcp)) break;
            if (tcp >= '0' && tcp <= '9') has_ascii_digit = true;
            size_t clen = (size_t)(next_p - p);
            if (tlen + clen < sizeof(tok)) {
                memcpy(tok + tlen, p, clen);
                tlen += clen;
            }
            p = next_p;
        }
        tok[tlen] = '\0';

        ChallengeTok ct;
        memset(&ct, 0, sizeof(ct));
        if (has_ascii_digit) {
            ct.kind = TOK_HARD_DIGIT;
            for (size_t i = 0u; i < tlen; i++) {
                if (tok[i] >= '0' && tok[i] <= '9') {
                    if (ct.ndigits < sizeof(ct.digits)) ct.digits[ct.ndigits] = tok[i];
                    ct.ndigits++;
                }
            }
        } else {
            bool ambig = false;
            char d = match_spoken_digit_word(tok, &ambig);
            if (d != '\0') {
                ct.kind = ambig ? TOK_AMBIG_DIGIT : TOK_HARD_DIGIT;
                ct.digits[0] = d;
                ct.ndigits   = 1u;
            }
        }

        if (ntok < ROSIE_ARRAY_LEN(toks)) {
            toks[ntok++] = ct;
        } else if (ct.kind == TOK_HARD_DIGIT) {
            overflow_digits += ct.ndigits;
        }
    }

    size_t total = 0u;
    for (size_t i = 0u; i < ntok; i++) {
        if (toks[i].kind == TOK_OTHER) continue;
        if (toks[i].kind == TOK_AMBIG_DIGIT) {
            bool left_num  = (i > 0u && toks[i - 1u].kind != TOK_OTHER);
            bool right_num = (i + 1u < ntok && toks[i + 1u].kind != TOK_OTHER);
            if (!left_num && !right_num) continue;
        }
        size_t stored = toks[i].ndigits < sizeof(toks[i].digits) ? toks[i].ndigits : sizeof(toks[i].digits);
        for (size_t j = 0u; j < stored; j++) {
            if (total < cap) digits_out[total] = toks[i].digits[j];
            total++;
        }
        if (toks[i].ndigits > stored) {
            total += (toks[i].ndigits - stored);
        }
    }
    total += overflow_digits;

    rosie_secure_zero(toks, sizeof(toks));
    rosie_secure_zero(lc, strlen(lc));
    free(lc);
    return total;
}

bool rosie_identity_verify_tier2_challenge(RosieSessionAuth *a,
                                           const char       *spoken_or_typed,
                                           const char       *speaker_name_opt,
                                           bool              physical_or_mobile_confirm,
                                           int64_t           now_ms) {
    if (!a || !a->tier2_active) return false;
    if (a->privacy.locked || a->meeting_active || a->playback_active) return false;

    /* Enforce 45 s TTL strictly and wipe expired codes immediately. */
    if (now_ms >= a->tier2_expires_ms) {
        clear_tier2(a);
        return false;
    }

    /* Require either physical/mobile confirmation OR active authenticated OWNER voice. */
    if (!physical_or_mobile_confirm) {
        if (!speaker_name_opt || !*speaker_name_opt) return false;
        if (a->session_owner[0] == '\0' || a->session_owner_role != ROSIE_ROLE_OWNER) return false;
        if (!rosie_str_ieq(speaker_name_opt, a->session_owner)) return false;
    }

    char digits[8];
    memset(digits, 0, sizeof(digits));
    size_t got = extract_challenge_digits(spoken_or_typed, digits, 4u);
    bool match = (got == 4u) && rosie_ct_memeq(digits, a->tier2_code, 4u);
    rosie_secure_zero(digits, sizeof(digits));

    if (!match) {
        a->tier2_attempts++;
        if (a->tier2_attempts >= ROSIE_ID_TIER2_MAX_ATTEMPTS) {
            clear_tier2(a);
        }
        return false;
    }

    /* Single-use: consume and wipe the challenge immediately upon verification. */
    clear_tier2(a);
    return true;
}
