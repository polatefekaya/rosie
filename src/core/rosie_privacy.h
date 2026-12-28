/* Pure C17 Privacy Guard, Auto-Hush, Halo State & Local PII Redactor (`src/core/rosie_privacy.{h,c}`).
 *
 * ZERO GLib / GTK / Wayland / OS-only headers in public API.
 * Tracks incognito mode, panic lock, sensitive-window auto-hush, room co-occupancy,
 * quiet-hours / whisper TTS attenuation, visual privacy halo state, and sub-millisecond
 * local redaction of PEM private keys, API secrets, emails, IBANs, Luhn cards, and phones.
 */
#ifndef ROSIE_CORE_PRIVACY_H
#define ROSIE_CORE_PRIVACY_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_HALO_OWNER = 0,
    ROSIE_HALO_TRUSTED,
    ROSIE_HALO_INCOGNITO,
    ROSIE_HALO_APPROVAL,
    ROSIE_HALO_LOCKED
} RosiePrivacyHalo;

typedef struct {
    bool    incognito;
    bool    locked;
    bool    auto_hushed;
    char    hush_reason[64];
    int64_t co_occupied_until_ms;
    int     quiet_start_hour; /* Default: 23 (11 PM) */
    int     quiet_end_hour;   /* Default:  7 ( 7 AM) */
} RosiePrivacyState;

/* Initialize `st` with defaults (`quiet_start_hour = 23`, `quiet_end_hour = 7`). */
void rosie_privacy_init(RosiePrivacyState *st);

/* Engage immediate panic lock (`locked = true`, `incognito = false`). */
void rosie_privacy_panic_lock(RosiePrivacyState *st);

/* Toggle ephemeral incognito mode. */
void rosie_privacy_set_incognito(RosiePrivacyState *st, bool on);

/* Return true if focused window belongs to a password manager, auth prompt,
 * private browser session, or banking/vault UI (case-insensitive UTF-8). */
bool rosie_privacy_is_sensitive_window(const char *app_id,
                                       const char *win_title,
                                       char *reason_out,
                                       size_t reason_cap);

/* Update `st->auto_hushed` and `st->hush_reason` from the active window; returns `auto_hushed`. */
bool rosie_privacy_update_window(RosiePrivacyState *st,
                                 const char *app_id,
                                 const char *win_title);

/* Return true only when disk writes (history/memory/audit/transcripts) are permitted. */
bool rosie_privacy_allows_disk_write(const RosiePrivacyState *st);

/* Return true if another speaker was recently heard within the co-occupancy window. */
bool rosie_privacy_is_co_occupied(const RosiePrivacyState *st, int64_t now_ms);

/* Record another voice detection, extending `co_occupied_until_ms` to `now_ms + hold_ms`. */
void rosie_privacy_note_other_voice(RosiePrivacyState *st, int64_t now_ms, int64_t hold_ms);

/* Compute the highest-priority visual privacy halo indicator for the HUD. */
RosiePrivacyHalo rosie_privacy_get_halo(const RosiePrivacyState *st,
                                        RosieRole active_role,
                                        bool waiting_tier2);

/* Compute TTS output gain and optional text-only mode from whisper RMS and quiet hours.
 * - Whisper (`0.0005 < mic_rms < 0.022`): sets `*text_only_out = true` and returns low gain.
 * - Quiet hours (`quiet_start_hour..quiet_end_hour`): returns `0.45f`.
 * - Normal (including zero-RMS typed turns): returns `1.0f`. */
float rosie_privacy_tts_gain(const RosiePrivacyState *st,
                             int local_hour,
                             float mic_rms,
                             bool *text_only_out);

/* Single-pass (<1 ms) local PII & secret redactor.
 * Redacts PEM private keys, API tokens, emails, IBANs, Luhn-valid cards, and +CC phones.
 * Always NUL-terminates `out` when `out && out_cap > 0`. Returns written length (excluding NUL). */
size_t rosie_privacy_redact_text(const char *in,
                                 char *out,
                                 size_t out_cap,
                                 uint32_t *redacted_count_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_PRIVACY_H */
