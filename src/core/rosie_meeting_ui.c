/* Pure C17 Platform-Agnostic UI State Machine for Rosie Meeting Hub & Meeting Vault. */
#include "rosie_meeting_ui.h"

#include "rosie_base.h"
#include "rosie_meeting.h"

#include <string.h>

static const char *const kLauncherLabels[] = {
    "Dual Call", "System", "Subtitles", "Transcribe", "Vault"
};

static const char *const kActionLabels[] = {
    "Bookmark", "Note", "Ask", "Missed?", "Subtitles", "Pause", "Finish", "Discard"
};

static const char *const kVaultDockLabels[ROSIE_VACT_COUNT] = {
    "Copy", "Actions", "Ask", "Template", "Notes", "Rename", "Play", "Open", "Import", "Delete"
};

void rosie_mhub_ui_init(RosieMeetingHubUi *ui) {
    if (!ui) return;
    memset(ui, 0, sizeof(*ui));
}

bool rosie_mhub_ui_toggle(RosieMeetingHubUi *ui, bool meeting_active, RosieMeetingCaptureMode default_cap) {
    if (!ui) return false;
    if (!meeting_active) {
        if (ui->mode == ROSIE_MHUB_LAUNCHER) {
            ui->mode = ROSIE_MHUB_COLLAPSED;
            return false;
        }
        ui->mode = ROSIE_MHUB_LAUNCHER;
        ui->selected_idx = (default_cap == ROSIE_MEETING_SYSTEM) ? 1 : 0;
        return true;
    }
    if (ui->mode == ROSIE_MHUB_COLLAPSED || ui->mode == ROSIE_MHUB_CALL_NUDGE) {
        ui->mode = ROSIE_MHUB_ACTIONS;
        ui->selected_idx = 0;
        ui->discard_armed = false;
        return true;
    }
    ui->mode = ROSIE_MHUB_COLLAPSED;
    ui->discard_armed = false;
    return false;
}

int rosie_mhub_ui_item_count(const RosieMeetingHubUi *ui) {
    if (!ui) return 0;
    if (ui->mode == ROSIE_MHUB_LAUNCHER)   return (int)ROSIE_ARRAY_LEN(kLauncherLabels);
    if (ui->mode == ROSIE_MHUB_ACTIONS)    return (int)ROSIE_ARRAY_LEN(kActionLabels);
    if (ui->mode == ROSIE_MHUB_FINISH_TPL) return (int)rosie_meeting_builtin_template_count() + 1; /* + Raw */
    return 0;
}

const char *rosie_mhub_ui_item_label(const RosieMeetingHubUi *ui, int idx, bool is_paused) {
    if (!ui || idx < 0) return "";
    if (ui->mode == ROSIE_MHUB_LAUNCHER) {
        return idx < (int)ROSIE_ARRAY_LEN(kLauncherLabels) ? kLauncherLabels[idx] : "";
    }
    if (ui->mode == ROSIE_MHUB_ACTIONS) {
        if (idx == 5 && is_paused) return "Resume";
        if (idx == 7 && ui->discard_armed) return "Discard?";
        return idx < (int)ROSIE_ARRAY_LEN(kActionLabels) ? kActionLabels[idx] : "";
    }
    if (ui->mode == ROSIE_MHUB_FINISH_TPL) {
        int n = (int)rosie_meeting_builtin_template_count();
        return (idx < n) ? rosie_meeting_builtin_template_label((size_t)idx) : "Raw";
    }
    return "";
}

void rosie_mhub_ui_step(RosieMeetingHubUi *ui, int delta) {
    if (!ui || delta == 0) return;
    int n = rosie_mhub_ui_item_count(ui);
    if (n <= 0) return;
    if (ui->mode == ROSIE_MHUB_FINISH_TPL) {
        ui->template_idx = (ui->template_idx + delta % n + n) % n;
        ui->selected_idx = ui->template_idx;
    } else {
        ui->selected_idx = (ui->selected_idx + delta % n + n) % n;
        if (ui->mode == ROSIE_MHUB_ACTIONS && ui->selected_idx != 7) {
            ui->discard_armed = false;
        }
    }
}

RosieMeetingUiCommand rosie_mhub_ui_confirm(RosieMeetingHubUi *ui, int idx_override, const char *default_tpl) {
    if (!ui) return ROSIE_MACT_NONE;
    int idx = (idx_override >= 0) ? idx_override : ui->selected_idx;

    if (ui->mode == ROSIE_MHUB_CALL_NUDGE) {
        ui->mode = ROSIE_MHUB_COLLAPSED;
        return ROSIE_MACT_START_DUAL;
    }
    if (ui->mode == ROSIE_MHUB_ANSWER) {
        ui->mode = ROSIE_MHUB_COLLAPSED;
        return ROSIE_MACT_COPY_ANSWER;
    }
    if (ui->mode == ROSIE_MHUB_LAUNCHER) {
        ui->mode = ROSIE_MHUB_COLLAPSED;
        switch (idx) {
            case 0: return ROSIE_MACT_START_DUAL;
            case 1: return ROSIE_MACT_START_SYSTEM;
            case 2: return ROSIE_MACT_START_SUBTITLES;
            case 3: return ROSIE_MACT_OPEN_FILE_PICKER;
            case 4: return ROSIE_MACT_OPEN_VAULT;
            default: return ROSIE_MACT_NONE;
        }
    }
    if (ui->mode == ROSIE_MHUB_ACTIONS) {
        if (idx != 7) ui->discard_armed = false;
        switch (idx) {
            case 0: ui->mode = ROSIE_MHUB_COLLAPSED;  return ROSIE_MACT_BOOKMARK;
            case 1: ui->mode = ROSIE_MHUB_NOTE_INPUT; return ROSIE_MACT_OPEN_NOTE;
            case 2: ui->mode = ROSIE_MHUB_ASK_INPUT;  return ROSIE_MACT_OPEN_ASK;
            case 3: ui->mode = ROSIE_MHUB_COLLAPSED;  return ROSIE_MACT_MISS;
            case 4: ui->mode = ROSIE_MHUB_COLLAPSED;  return ROSIE_MACT_CYCLE_SUBTITLES;
            case 5: ui->mode = ROSIE_MHUB_COLLAPSED;  return ROSIE_MACT_TOGGLE_PAUSE;
            case 6:
                ui->mode = ROSIE_MHUB_FINISH_TPL;
                ui->template_idx = 0;
                if (default_tpl && *default_tpl) {
                    for (size_t i = 0; i < rosie_meeting_builtin_template_count(); i++) {
                        if (rosie_str_ieq(default_tpl, rosie_meeting_builtin_template_name(i))) {
                            ui->template_idx = (int)i;
                            break;
                        }
                    }
                }
                ui->selected_idx = ui->template_idx;
                return ROSIE_MACT_OPEN_FINISH;
            case 7:
                if (!ui->discard_armed) {
                    ui->discard_armed = true;
                    return ROSIE_MACT_NONE;
                }
                ui->discard_armed = false;
                ui->mode = ROSIE_MHUB_COLLAPSED;
                return ROSIE_MACT_CANCEL_MEETING;
            default:
                return ROSIE_MACT_NONE;
        }
    }
    if (ui->mode == ROSIE_MHUB_FINISH_TPL) {
        ui->template_idx = idx;
        ui->mode = ROSIE_MHUB_COLLAPSED;
        return ROSIE_MACT_FINISH_TEMPLATE;
    }
    return ROSIE_MACT_NONE;
}

RosieMeetingUiCommand rosie_mhub_ui_escape(RosieMeetingHubUi *ui) {
    if (!ui || ui->mode == ROSIE_MHUB_COLLAPSED) return ROSIE_MACT_NONE;
    ui->mode = ROSIE_MHUB_COLLAPSED;
    ui->discard_armed = false;
    return ROSIE_MACT_DISMISS;
}

bool rosie_mhub_ui_wants_keyboard(const RosieMeetingHubUi *ui) {
    return ui && ui->mode != ROSIE_MHUB_COLLAPSED && ui->mode != ROSIE_MHUB_CALL_NUDGE;
}

/* ---------- Meeting Vault State Machine ---------- */

void rosie_vault_ui_init(RosieVaultUi *ui) {
    if (!ui) return;
    memset(ui, 0, sizeof(*ui));
}

int rosie_vault_ui_dock_count(const RosieVaultUi *ui) {
    if (!ui) return 0;
    if (ui->mode == ROSIE_VUI_INSPECT)  return ROSIE_VACT_COUNT;
    if (ui->mode == ROSIE_VUI_TEMPLATE) return (int)rosie_meeting_builtin_template_count();
    return 0;
}

const char *rosie_vault_ui_tab_name(RosieVaultTab tab) {
    switch (tab) {
        case ROSIE_VTAB_SUMMARY:    return "Summary";
        case ROSIE_VTAB_NOTES:      return "Notes & Highlights";
        case ROSIE_VTAB_TRANSCRIPT: return "Transcript";
        case ROSIE_VTAB_ACTIONS:    return "Action Items";
        default:                    return "Summary";
    }
}

void rosie_vault_ui_cycle_tab(RosieVaultUi *ui) {
    if (!ui) return;
    ui->tab = (RosieVaultTab)(((int)ui->tab + 1) % (int)ROSIE_VTAB_COUNT);
    ui->show_transcript = (ui->tab == ROSIE_VTAB_TRANSCRIPT);
}

const char *rosie_vault_ui_dock_label(const RosieVaultUi *ui, int idx) {
    if (!ui || idx < 0) return "";
    if (ui->mode == ROSIE_VUI_INSPECT) {
        if (idx == ROSIE_VACT_TOGGLE_TRANSCRIPT) {
            /* Show the NEXT view label so the user always knows what clicking switches to! */
            RosieVaultTab next = (RosieVaultTab)(((int)ui->tab + 1) % (int)ROSIE_VTAB_COUNT);
            if (next == ROSIE_VTAB_SUMMARY)    return "Summary";
            if (next == ROSIE_VTAB_NOTES)      return "Notes";
            if (next == ROSIE_VTAB_TRANSCRIPT) return "Transcript";
            return "Tasks";
        }
        if (idx == ROSIE_VACT_PLAY_AUDIO && ui->playing_audio) return "Stop";
        if (idx == ROSIE_VACT_DELETE && ui->delete_armed)      return "Confirm?";
        return idx < ROSIE_VACT_COUNT ? kVaultDockLabels[idx] : "";
    }
    if (ui->mode == ROSIE_VUI_TEMPLATE) {
        return idx < (int)rosie_meeting_builtin_template_count()
            ? rosie_meeting_builtin_template_label((size_t)idx) : "";
    }
    return "";
}

void rosie_vault_ui_dock_step(RosieVaultUi *ui, int delta) {
    if (!ui || delta == 0) return;
    int n = rosie_vault_ui_dock_count(ui);
    if (n <= 0) return;
    if (ui->mode == ROSIE_VUI_TEMPLATE) {
        ui->template_idx = (ui->template_idx + delta % n + n) % n;
    } else if (ui->mode == ROSIE_VUI_INSPECT) {
        ui->action_idx = (ui->action_idx + delta % n + n) % n;
        if (ui->action_idx != ROSIE_VACT_DELETE) ui->delete_armed = false;
    }
}
