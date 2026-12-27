/* Pure C17 Platform-Agnostic UI State Machine for Rosie Meeting Hub & Meeting Vault.
 *
 * ZERO GLib, ZERO GTK, ZERO Win32, ZERO Cairo — shared identically across Linux (GTK4/Cairo),
 * Windows (Direct2D/DirectComposition), Android (Kotlin/JNI), and future iOS!
 *
 * Guarantees ONE unified Rosie UX across every platform:
 *  - Same morphing glass-pill dock items, labels, and keyboard navigation
 *  - Same Launcher -> Live Actions -> Template Finish flow
 *  - Same Floating Wheel -> Inspect Action Dock Vault flow
 */
#ifndef ROSIE_CORE_MEETING_UI_H
#define ROSIE_CORE_MEETING_UI_H

#include "rosie_config.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- Meeting Hub Pill State Machine ---------- */
typedef enum {
    ROSIE_MHUB_COLLAPSED = 0,
    ROSIE_MHUB_LAUNCHER,      /* Idle pill dock: Dual · System · Subtitles · Transcribe · Vault */
    ROSIE_MHUB_ACTIONS,       /* Live pill dock: Bookmark · Note · Ask · Subtitles · Pause · Finish */
    ROSIE_MHUB_NOTE_INPUT,    /* Pill morphs into borderless 1-line Quick Note input */
    ROSIE_MHUB_ASK_INPUT,     /* Pill morphs into borderless 1-line Mid-Call Ask input */
    ROSIE_MHUB_FINISH_TPL,    /* Pill morphs into Template choice dock on Finish */
    ROSIE_MHUB_ANSWER,        /* Answer floats in open space above pill over dark contrast mist */
    ROSIE_MHUB_CALL_NUDGE,    /* Gentle call-detected whisper in the pill */
} RosieMeetingHubMode;

typedef enum {
    ROSIE_MACT_NONE = 0,
    ROSIE_MACT_START_DUAL,
    ROSIE_MACT_START_SYSTEM,
    ROSIE_MACT_START_SUBTITLES,
    ROSIE_MACT_OPEN_FILE_PICKER,
    ROSIE_MACT_OPEN_VAULT,
    ROSIE_MACT_BOOKMARK,
    ROSIE_MACT_OPEN_NOTE,
    ROSIE_MACT_OPEN_ASK,
    ROSIE_MACT_MISS,
    ROSIE_MACT_CYCLE_SUBTITLES,
    ROSIE_MACT_TOGGLE_PAUSE,
    ROSIE_MACT_OPEN_FINISH,
    ROSIE_MACT_FINISH_TEMPLATE, /* uses template_idx (or "raw" if >= builtin count) */
    ROSIE_MACT_CANCEL_MEETING,
    ROSIE_MACT_COPY_ANSWER,
    ROSIE_MACT_PIN_ANSWER,
    ROSIE_MACT_DISMISS,
} RosieMeetingUiCommand;

typedef struct {
    RosieMeetingHubMode mode;
    int                 selected_idx;
    int                 template_idx;
    bool                discard_armed; /* 2-step safe confirmation before discarding live meeting */
} RosieMeetingHubUi;

void rosie_mhub_ui_init(RosieMeetingHubUi *ui);

/* Toggle hub open/closed cleanly depending on whether a meeting is currently active. */
bool rosie_mhub_ui_toggle(RosieMeetingHubUi *ui, bool meeting_active, RosieMeetingCaptureMode default_cap);

/* Number of items currently shown inside the morphing pill dock (0 if input/collapsed). */
int         rosie_mhub_ui_item_count(const RosieMeetingHubUi *ui);
const char *rosie_mhub_ui_item_label(const RosieMeetingHubUi *ui, int idx, bool is_paused);

/* Navigate left/right inside the morphing pill dock. */
void rosie_mhub_ui_step(RosieMeetingHubUi *ui, int delta);

/* Confirm current focused item (Enter or click) and return high-level command to execute. */
RosieMeetingUiCommand rosie_mhub_ui_confirm(RosieMeetingHubUi *ui, int idx_override, const char *default_tpl);

/* Escape/dismiss handling: returns ROSIE_MACT_DISMISS when transitioning to collapsed. */
RosieMeetingUiCommand rosie_mhub_ui_escape(RosieMeetingHubUi *ui);

/* True when the overlay MUST hold exclusive keyboard focus (never letting YouTube/apps steal keys!). */
bool rosie_mhub_ui_wants_keyboard(const RosieMeetingHubUi *ui);

/* ---------- Meeting Vault State Machine (Unified with History Picker!) ---------- */
typedef enum {
    ROSIE_VUI_WHEEL = 0,     /* Open-space DoF blurred meeting wheel above search pill */
    ROSIE_VUI_INSPECT,       /* Open-space Summary/Notes/Transcript above morphing action dock pill */
    ROSIE_VUI_ASK,           /* Pill morphs into borderless Ask input */
    ROSIE_VUI_TEMPLATE,      /* Pill morphs into Re-summarize Template strip */
    ROSIE_VUI_RENAME,        /* Pill morphs into Speaker Rename input ("Speaker 2 = Alex") */
} RosieVaultUiMode;

typedef enum {
    ROSIE_VTAB_SUMMARY = 0,
    ROSIE_VTAB_NOTES,        /* Quick Notes + ★ Visual Highlights + Q&As */
    ROSIE_VTAB_TRANSCRIPT,
    ROSIE_VTAB_ACTIONS,
    ROSIE_VTAB_COUNT
} RosieVaultTab;

typedef enum {
    ROSIE_VACT_COPY_SUMMARY = 0,
    ROSIE_VACT_COPY_ACTIONS,
    ROSIE_VACT_ASK,
    ROSIE_VACT_TEMPLATE,
    ROSIE_VACT_TOGGLE_TRANSCRIPT, /* Cycles Summary -> Notes & Slides -> Transcript -> Actions */
    ROSIE_VACT_RENAME_SPEAKER,
    ROSIE_VACT_PLAY_AUDIO,
    ROSIE_VACT_OPEN_MD,
    ROSIE_VACT_IMPORT_FILE,
    ROSIE_VACT_DELETE,
    ROSIE_VACT_COUNT
} RosieVaultAction;

typedef struct {
    RosieVaultUiMode mode;
    int              action_idx;
    int              template_idx;
    RosieVaultTab    tab;
    bool             show_transcript; /* kept in sync with `tab == ROSIE_VTAB_TRANSCRIPT` */
    bool             delete_armed;    /* 2-step confirmation before permanent vault deletion */
    bool             playing_audio;   /* toggles Play / Stop label */
} RosieVaultUi;

void        rosie_vault_ui_init(RosieVaultUi *ui);
int         rosie_vault_ui_dock_count(const RosieVaultUi *ui);
const char *rosie_vault_ui_dock_label(const RosieVaultUi *ui, int idx);
void        rosie_vault_ui_dock_step(RosieVaultUi *ui, int delta);
void        rosie_vault_ui_cycle_tab(RosieVaultUi *ui);
const char *rosie_vault_ui_tab_name(RosieVaultTab tab);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_MEETING_UI_H */
