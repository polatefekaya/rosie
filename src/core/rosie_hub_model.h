/* Pure C17 Platform-Agnostic Game-Style Main Menu Hub Model (`src/core/rosie_hub_model.{h,c}`).
 *
 * ZERO GLib, ZERO GTK, ZERO Win32, ZERO OS GUI headers — 100% portable C17 shared identically
 * between Linux GTK4 (`src/settings.c`) and Windows Win32 (`src/win32/win_settings.c`).
 *
 * Provides:
 *   1. Game-UI Screen & Esc Back-Stack (`Home -> Settings Browse -> Settings Edit` and back)
 *   2. 5 uncrowded Home Menu pillars (`Chat`, `Meeting`, `Vault`, `Profiles`, `Settings`)
 *      with crisp Level-2 action IDs, labels, and plain-English descriptions
 *   3. Fast, mtime-cached `RosieHubStatus` reader (speakers.json, audit.jsonl, bridge.token,
 *      iot.json, privacy flags) + quiet 1-line status whisper formatter
 *   4. Portable `0700` vault directory resolver (`rosie_hub_vault_dir`)
 */
#ifndef ROSIE_CORE_HUB_MODEL_H
#define ROSIE_CORE_HUB_MODEL_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_iot.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 1. Game-Style Screen & Esc Back-Stack ---------- */

typedef enum {
    ROSIE_HUB_SCREEN_HOME     = 0,
    ROSIE_HUB_SCREEN_SETTINGS = 1
} RosieHubScreen;

typedef enum {
    ROSIE_HUB_BACK_EXIT_EDIT = 0, /* Exit Settings Edit / inline modal -> stay on current screen */
    ROSIE_HUB_BACK_TO_HOME,       /* Step back from Settings Browse -> Hub Home */
    ROSIE_HUB_BACK_CLOSE          /* Close Hub from Home */
} RosieHubBackAction;

typedef enum {
    ROSIE_HUB_PILLAR_CHAT = 0,
    ROSIE_HUB_PILLAR_MEETING,
    ROSIE_HUB_PILLAR_VAULT,
    ROSIE_HUB_PILLAR_PROFILES,
    ROSIE_HUB_PILLAR_SETTINGS,
    ROSIE_HUB_PILLAR_COUNT
} RosieHubPillar;

typedef enum {
    ROSIE_HUB_ACT_NONE = 0,

    /* Chat */
    ROSIE_HUB_ACT_CHAT_START,
    ROSIE_HUB_ACT_CHAT_SCREEN,
    ROSIE_HUB_ACT_CHAT_INCOGNITO,

    /* Meeting */
    ROSIE_HUB_ACT_MEETING_LIVE,
    ROSIE_HUB_ACT_MEETING_START,
    ROSIE_HUB_ACT_MEETING_SYSTEM,
    ROSIE_HUB_ACT_MEETING_SUBTITLES,
    ROSIE_HUB_ACT_MEETING_VAULT,

    /* Vault */
    ROSIE_HUB_ACT_VAULT_PRIVATE,
    ROSIE_HUB_ACT_VAULT_SHARED,
    ROSIE_HUB_ACT_VAULT_RECONCILE,
    ROSIE_HUB_ACT_VAULT_VERIFY_AUDIT,

    /* Profiles */
    ROSIE_HUB_ACT_PROFILE_MANAGE,
    ROSIE_HUB_ACT_PROFILE_ENROLL,

    /* Settings */
    ROSIE_HUB_ACT_SETTINGS_ROSIE,

    ROSIE_HUB_ACT_COUNT
} RosieHubActionId;

typedef struct {
    RosieHubActionId id;
    RosieHubPillar   pillar;
    const char      *label;
    const char      *description;
    bool             destructive;
} RosieHubActionMeta;

typedef struct {
    RosieHubPillar            id;
    const char               *label;
    const char               *description;
    const RosieHubActionMeta *actions;
    size_t                    action_count;
} RosieHubPillarMeta;

typedef struct {
    RosieHubScreen screen;
    RosieHubPillar selected_pillar;
    int            selected_action;
    bool           started_in_settings;
    bool           settings_system_tab; /* false = Rosie Settings, true = System Engine Settings */
    bool           meeting_active;      /* live meeting ongoing -> Meeting pillar shows Live Meeting */
} RosieHubNavState;

/* Initialize Game-UI navigation state (`start_in_settings == false` opens on Hub Home). */
void rosie_hub_nav_init(RosieHubNavState *nav, bool start_in_settings);

/* Transition from Home -> Settings (preserving Rosie Settings tab by default). */
void rosie_hub_nav_enter_settings(RosieHubNavState *nav);

/* Transition from Home -> Settings selecting Rosie (false) or System Engine (true) tab. */
void rosie_hub_nav_enter_settings_tab(RosieHubNavState *nav, bool system_engine);

/* Game-UI Esc back-stack:
 *   Settings Edit   -> ROSIE_HUB_BACK_EXIT_EDIT (stays in Settings Browse)
 *   Settings Browse -> ROSIE_HUB_BACK_TO_HOME   (returns to Hub Home on Settings pillar)
 *   Hub Home        -> ROSIE_HUB_BACK_CLOSE     (closes menu) */
RosieHubBackAction rosie_hub_nav_back(RosieHubNavState *nav, bool in_edit_mode);

/* Pillar & Level-2 action navigation helpers for identical Linux/Win32 keyboard/wheel feel. */
void             rosie_hub_nav_select_pillar(RosieHubNavState *nav, RosieHubPillar pillar);
void             rosie_hub_nav_step_pillar(RosieHubNavState *nav, int delta);
void             rosie_hub_nav_step_action(RosieHubNavState *nav, int delta);
void             rosie_hub_nav_set_meeting_active(RosieHubNavState *nav, bool active);
RosieHubActionId rosie_hub_nav_current_action(const RosieHubNavState *nav);

/* ---------- 2. Home Menu Pillar & Action Metadata Registry ---------- */

size_t                    rosie_hub_pillar_count(void);
const RosieHubPillarMeta *rosie_hub_pillar_meta(RosieHubPillar pillar);
size_t                    rosie_hub_pillar_action_count(RosieHubPillar pillar);
const RosieHubActionMeta *rosie_hub_pillar_action(RosieHubPillar pillar, size_t idx);
size_t                    rosie_hub_pillar_action_count_for(const RosieHubNavState *nav, RosieHubPillar pillar);
const RosieHubActionMeta *rosie_hub_pillar_action_for(const RosieHubNavState *nav, RosieHubPillar pillar, size_t idx);
const RosieHubActionMeta *rosie_hub_action_meta(RosieHubActionId id);

/* ---------- 3. Fast Cached Hub Status & Quiet 1-Line Whisper ---------- */

typedef struct {
    /* Speaker / identity summary (from speakers.json) */
    size_t          profile_count;
    char            owner_name[64];
    RosieRole       owner_role;
    bool            owner_enrolled;

    /* Tamper-evident audit status (from audit.jsonl, mtime-cached) */
    bool            audit_present;
    bool            audit_ok;
    size_t          audit_entries;
    size_t          audit_bad_line;

    /* Local Semantic UI Bridge auth token status (from bridge.token) */
    bool            bridge_token_present;

    /* Local IoT summary (from iot.json) */
    bool            iot_configured;
    bool            iot_enabled;
    RosieIotBackend iot_backend;
    size_t          iot_device_count;

    /* Privacy flags mirrored from RosieConfig */
    bool            incognito;
    bool            auto_hush;
    bool            quiet_hours;
    int             idle_lock_min;

    /* Live meeting runtime status (from meeting_status.json) */
    bool            meeting_active;
    bool            meeting_paused;
    int64_t         meeting_elapsed_ms;
    size_t          meeting_segments;

    /* Unified SQLite v3 Knowledge & Drop-Vault summary (from rosie.sqlite) */
    bool            db_ok;
    uint32_t        db_schema_ver;
    uint32_t        db_vault_files;
    uint32_t        db_memory_facts;
    uint32_t        db_kg_edges;

    /* Quiet 1-line status whisper (e.g. "You · Owner", "Incognito · You", "Audit Alert · You") */
    char            whisper[192];

    /* Internal mtime cache for fast repeat refreshes */
    uint32_t        cache_magic;
    int64_t         cached_audit_mtime_us;
    char            cached_audit_path[512];
} RosieHubStatus;

/* Zero-initialize `st` and reset cache state. */
void rosie_hub_status_init(RosieHubStatus *st);

/* Force next `rosie_hub_status_refresh()` to re-verify `audit.jsonl` even if mtime is unchanged. */
void rosie_hub_status_invalidate_cache(RosieHubStatus *st);

/* Refresh `st` from `cfg`, `data_dir` (NULL -> default Rosie data dir), and `iot_path`
 * (NULL -> default `~/.config/rosie/iot.json`). Safe to call repeatedly (audit verification
 * is mtime-cached). Formats `st->whisper` as a quiet, clutter-free 1-line summary. */
bool rosie_hub_status_refresh(RosieHubStatus    *st,
                              const RosieConfig *cfg,
                              const char        *data_dir,
                              const char        *iot_path);

/* ---------- 4. Portable Vault Directory Helper ---------- */

/* Resolve Private (`<data_dir>/files/owner`) or Shared (`<data_dir>/files/everyone`) vault
 * directory into `out[0..cap)` and create it with `0700` permissions if missing.
 * Pass `data_dir == NULL` to use the default Rosie user data directory. */
bool rosie_hub_vault_dir(const char *data_dir, bool shared, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_HUB_MODEL_H */
