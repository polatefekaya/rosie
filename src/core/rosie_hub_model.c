/* Pure C17 Platform-Agnostic Game-Style Main Menu Hub Model (`src/core/rosie_hub_model.c`).
 *
 * ZERO GLib, ZERO GTK, ZERO Win32 GUI headers — portable across Linux/POSIX and Windows MinGW.
 */
#include "core/rosie_hub_model.h"

#include "core/rosie_db.h"
#include "core/rosie_pqc.h"
#include "core/rosie_speaker.h"
#include "core/rosie_sqlite_stores.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#define ROSIE_HUB_STATUS_CACHE_MAGIC 0x52485542u /* "RHUB" */

/* ---------- 1. Home Menu Pillar & Level-2 Action Tables ---------- */

static const RosieHubActionMeta kChatActions[] = {
    {
        ROSIE_HUB_ACT_CHAT_START,
        ROSIE_HUB_PILLAR_CHAT,
        "Voice Chat",
        "Live voice chat",
        false
    },
    {
        ROSIE_HUB_ACT_CHAT_SCREEN,
        ROSIE_HUB_PILLAR_CHAT,
        "Look",
        "Inspect screen",
        false
    },
    {
        ROSIE_HUB_ACT_CHAT_INCOGNITO,
        ROSIE_HUB_PILLAR_CHAT,
        "Incognito",
        "Zero disk writes",
        false
    }
};

static const RosieHubActionMeta kMeetingLiveActions[] = {
    {
        ROSIE_HUB_ACT_MEETING_LIVE,
        ROSIE_HUB_PILLAR_MEETING,
        "Live Meeting",
        "Open active meeting controls",
        false
    },
    {
        ROSIE_HUB_ACT_MEETING_SUBTITLES,
        ROSIE_HUB_PILLAR_MEETING,
        "Subtitles",
        "Live on-screen captions",
        false
    },
    {
        ROSIE_HUB_ACT_MEETING_VAULT,
        ROSIE_HUB_PILLAR_MEETING,
        "Vault",
        "Past meetings",
        false
    }
};

static const RosieHubActionMeta kMeetingActions[] = {
    {
        ROSIE_HUB_ACT_MEETING_START,
        ROSIE_HUB_PILLAR_MEETING,
        "Record",
        "Mic and system audio",
        false
    },
    {
        ROSIE_HUB_ACT_MEETING_SYSTEM,
        ROSIE_HUB_PILLAR_MEETING,
        "System Audio",
        "Playback audio only",
        false
    },
    {
        ROSIE_HUB_ACT_MEETING_SUBTITLES,
        ROSIE_HUB_PILLAR_MEETING,
        "Subtitles",
        "Live on-screen captions",
        false
    },
    {
        ROSIE_HUB_ACT_MEETING_VAULT,
        ROSIE_HUB_PILLAR_MEETING,
        "Vault",
        "Past meetings",
        false
    }
};

static const RosieHubActionMeta kVaultActions[] = {
    {
        ROSIE_HUB_ACT_VAULT_PRIVATE,
        ROSIE_HUB_PILLAR_VAULT,
        "Private",
        "Open private folder",
        false
    },
    {
        ROSIE_HUB_ACT_VAULT_SHARED,
        ROSIE_HUB_PILLAR_VAULT,
        "Shared",
        "Open shared folder",
        false
    },
    {
        ROSIE_HUB_ACT_VAULT_RECONCILE,
        ROSIE_HUB_PILLAR_VAULT,
        "Sync & Index",
        "Reconcile vault & embeddings",
        false
    },
    {
        ROSIE_HUB_ACT_VAULT_VERIFY_AUDIT,
        ROSIE_HUB_PILLAR_VAULT,
        "Audit",
        "Check audit chain",
        false
    }
};

static const RosieHubActionMeta kProfileActions[] = {
    {
        ROSIE_HUB_ACT_PROFILE_MANAGE,
        ROSIE_HUB_PILLAR_PROFILES,
        "Manage",
        "Edit speaker profiles",
        false
    },
    {
        ROSIE_HUB_ACT_PROFILE_ENROLL,
        ROSIE_HUB_PILLAR_PROFILES,
        "Enroll",
        "5s mic voiceprint",
        false
    }
};

static const RosieHubActionMeta kSettingsActions[] = {
    {
        ROSIE_HUB_ACT_SETTINGS_ROSIE,
        ROSIE_HUB_PILLAR_SETTINGS,
        "Settings",
        "All Rosie settings",
        false
    }
};

static const RosieHubPillarMeta kPillars[ROSIE_HUB_PILLAR_COUNT] = {
    {
        ROSIE_HUB_PILLAR_CHAT,
        "Chat",
        "Voice and screen",
        kChatActions,
        ROSIE_ARRAY_LEN(kChatActions)
    },
    {
        ROSIE_HUB_PILLAR_MEETING,
        "Meeting",
        "Record and captions",
        kMeetingActions,
        ROSIE_ARRAY_LEN(kMeetingActions)
    },
    {
        ROSIE_HUB_PILLAR_VAULT,
        "Vault",
        "Local drop folders",
        kVaultActions,
        ROSIE_ARRAY_LEN(kVaultActions)
    },
    {
        ROSIE_HUB_PILLAR_PROFILES,
        "Profiles",
        "Speaker voiceprints",
        kProfileActions,
        ROSIE_ARRAY_LEN(kProfileActions)
    },
    {
        ROSIE_HUB_PILLAR_SETTINGS,
        "Settings",
        "All Rosie settings",
        kSettingsActions,
        ROSIE_ARRAY_LEN(kSettingsActions)
    }
};

size_t rosie_hub_pillar_count(void) {
    return (size_t)ROSIE_HUB_PILLAR_COUNT;
}

const RosieHubPillarMeta *rosie_hub_pillar_meta(RosieHubPillar pillar) {
    if ((int)pillar < 0 || pillar >= ROSIE_HUB_PILLAR_COUNT) {
        return &kPillars[ROSIE_HUB_PILLAR_CHAT];
    }
    return &kPillars[pillar];
}

size_t rosie_hub_pillar_action_count(RosieHubPillar pillar) {
    return rosie_hub_pillar_meta(pillar)->action_count;
}

const RosieHubActionMeta *rosie_hub_pillar_action(RosieHubPillar pillar, size_t idx) {
    const RosieHubPillarMeta *pm = rosie_hub_pillar_meta(pillar);
    if (!pm || idx >= pm->action_count) return NULL;
    return &pm->actions[idx];
}

size_t rosie_hub_pillar_action_count_for(const RosieHubNavState *nav, RosieHubPillar pillar) {
    if (pillar == ROSIE_HUB_PILLAR_MEETING && nav && nav->meeting_active) {
        return ROSIE_ARRAY_LEN(kMeetingLiveActions);
    }
    return rosie_hub_pillar_action_count(pillar);
}

const RosieHubActionMeta *rosie_hub_pillar_action_for(const RosieHubNavState *nav,
                                                      RosieHubPillar pillar,
                                                      size_t idx) {
    if (pillar == ROSIE_HUB_PILLAR_MEETING && nav && nav->meeting_active) {
        if (idx >= ROSIE_ARRAY_LEN(kMeetingLiveActions)) return NULL;
        return &kMeetingLiveActions[idx];
    }
    return rosie_hub_pillar_action(pillar, idx);
}

const RosieHubActionMeta *rosie_hub_action_meta(RosieHubActionId id) {
    for (size_t p = 0u; p < (size_t)ROSIE_HUB_PILLAR_COUNT; p++) {
        for (size_t a = 0u; a < kPillars[p].action_count; a++) {
            if (kPillars[p].actions[a].id == id) {
                return &kPillars[p].actions[a];
            }
        }
    }
    for (size_t a = 0u; a < ROSIE_ARRAY_LEN(kMeetingLiveActions); a++) {
        if (kMeetingLiveActions[a].id == id) return &kMeetingLiveActions[a];
    }
    return NULL;
}

/* ---------- 2. Game-UI Navigation & Esc Back-Stack ---------- */

static int wrap_index(int cur, int delta, int count) {
    if (count <= 0) return 0;
    int next = (cur + delta) % count;
    if (next < 0) next += count;
    return next;
}

void rosie_hub_nav_init(RosieHubNavState *nav, bool start_in_settings) {
    if (!nav) return;
    memset(nav, 0, sizeof(*nav));
    nav->screen              = start_in_settings ? ROSIE_HUB_SCREEN_SETTINGS : ROSIE_HUB_SCREEN_HOME;
    nav->selected_pillar     = start_in_settings ? ROSIE_HUB_PILLAR_SETTINGS : ROSIE_HUB_PILLAR_CHAT;
    nav->selected_action     = 0;
    nav->started_in_settings = start_in_settings;
    nav->settings_system_tab = false;
}

void rosie_hub_nav_enter_settings(RosieHubNavState *nav) {
    if (!nav) return;
    nav->screen          = ROSIE_HUB_SCREEN_SETTINGS;
    nav->selected_pillar = ROSIE_HUB_PILLAR_SETTINGS;
    nav->selected_action = 0;
}

void rosie_hub_nav_enter_settings_tab(RosieHubNavState *nav, bool system_engine) {
    if (!nav) return;
    nav->screen              = ROSIE_HUB_SCREEN_SETTINGS;
    nav->selected_pillar     = ROSIE_HUB_PILLAR_SETTINGS;
    nav->selected_action     = 0;
    nav->settings_system_tab = system_engine;
}

RosieHubBackAction rosie_hub_nav_back(RosieHubNavState *nav, bool in_edit_mode) {
    if (!nav) return ROSIE_HUB_BACK_CLOSE;
    if (in_edit_mode) {
        return ROSIE_HUB_BACK_EXIT_EDIT;
    }
    if (nav->screen == ROSIE_HUB_SCREEN_SETTINGS) {
        nav->screen = ROSIE_HUB_SCREEN_HOME;
        if ((int)nav->selected_pillar < 0 || nav->selected_pillar >= ROSIE_HUB_PILLAR_COUNT) {
            nav->selected_pillar = ROSIE_HUB_PILLAR_SETTINGS;
        }
        size_t cnt = rosie_hub_pillar_action_count_for(nav, nav->selected_pillar);
        if (cnt == 0u || nav->selected_action < 0 || (size_t)nav->selected_action >= cnt) {
            nav->selected_action = 0;
        }
        return ROSIE_HUB_BACK_TO_HOME;
    }
    return ROSIE_HUB_BACK_CLOSE;
}

void rosie_hub_nav_select_pillar(RosieHubNavState *nav, RosieHubPillar pillar) {
    if (!nav) return;
    if ((int)pillar < 0 || pillar >= ROSIE_HUB_PILLAR_COUNT) {
        pillar = ROSIE_HUB_PILLAR_CHAT;
    }
    if (nav->selected_pillar != pillar) {
        nav->selected_pillar = pillar;
        nav->selected_action = 0;
    } else {
        size_t cnt = rosie_hub_pillar_action_count_for(nav, pillar);
        if (cnt == 0u || nav->selected_action < 0 || (size_t)nav->selected_action >= cnt) {
            nav->selected_action = 0;
        }
    }
}

void rosie_hub_nav_step_pillar(RosieHubNavState *nav, int delta) {
    if (!nav) return;
    int next = wrap_index((int)nav->selected_pillar, delta, (int)ROSIE_HUB_PILLAR_COUNT);
    rosie_hub_nav_select_pillar(nav, (RosieHubPillar)next);
}

void rosie_hub_nav_step_action(RosieHubNavState *nav, int delta) {
    if (!nav) return;
    size_t cnt = rosie_hub_pillar_action_count_for(nav, nav->selected_pillar);
    if (cnt == 0u) {
        nav->selected_action = 0;
        return;
    }
    nav->selected_action = wrap_index(nav->selected_action, delta, (int)cnt);
}

void rosie_hub_nav_set_meeting_active(RosieHubNavState *nav, bool active) {
    if (!nav) return;
    bool changed = (nav->meeting_active != active);
    nav->meeting_active = active;
    if (changed && nav->selected_pillar == ROSIE_HUB_PILLAR_MEETING) {
        size_t cnt = rosie_hub_pillar_action_count_for(nav, ROSIE_HUB_PILLAR_MEETING);
        if (cnt == 0u || nav->selected_action < 0 || (size_t)nav->selected_action >= cnt) {
            nav->selected_action = 0;
        }
    }
}

RosieHubActionId rosie_hub_nav_current_action(const RosieHubNavState *nav) {
    if (!nav || nav->selected_action < 0) return ROSIE_HUB_ACT_NONE;
    const RosieHubActionMeta *am = rosie_hub_pillar_action_for(nav, nav->selected_pillar,
                                                               (size_t)nav->selected_action);
    return am ? am->id : ROSIE_HUB_ACT_NONE;
}

/* ---------- 3. Status Refresh & Quiet 1-Line Whisper ---------- */

static char *resolve_rosie_data_dir(const char *data_dir_opt) {
    if (data_dir_opt && *data_dir_opt) return rosie_strdup(data_dir_opt);
    char *base = rosie_user_data_dir();
    if (!base) return NULL;
    char *full = rosie_fs_join(base, "rosie");
    free(base);
    return full;
}

static bool token_file_is_nonempty(const char *path) {
    if (!path || !*path || !rosie_fs_exists(path)) return false;
    size_t len = 0u;
    char *raw = rosie_fs_read_file(path, &len);
    if (!raw) return false;
    char *trimmed = rosie_str_trim_inplace(raw);
    bool present = (trimmed && trimmed[0] != '\0');
    rosie_secure_zero(raw, len);
    free(raw);
    return present;
}

static void format_status_whisper(RosieHubStatus *st) {
    bool audit_alert = (st->audit_present && !st->audit_ok);

    /* Keep Hub Home completely clean in normal operation — profiles work silently
     * in the background and live inside Settings -> Profiles. Only surface abnormal
     * privacy/security alerts on Home. */
    if (audit_alert && st->incognito) {
        rosie_strlcpy(st->whisper, "Audit Alert \xC2\xB7 Incognito", sizeof(st->whisper));
    } else if (audit_alert) {
        rosie_strlcpy(st->whisper, "Audit Alert", sizeof(st->whisper));
    } else if (st->incognito) {
        rosie_strlcpy(st->whisper, "Incognito", sizeof(st->whisper));
    } else {
        st->whisper[0] = '\0';
    }
}

void rosie_hub_status_init(RosieHubStatus *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    rosie_strlcpy(st->owner_name, "You", sizeof(st->owner_name));
    st->owner_role  = ROSIE_ROLE_OWNER;
    st->audit_ok    = true;
    st->cache_magic = ROSIE_HUB_STATUS_CACHE_MAGIC;
}

void rosie_hub_status_invalidate_cache(RosieHubStatus *st) {
    if (!st) return;
    st->cached_audit_mtime_us = 0;
    st->cached_audit_path[0]  = '\0';
}

bool rosie_hub_status_refresh(RosieHubStatus    *st,
                              const RosieConfig *cfg,
                              const char        *data_dir,
                              const char        *iot_path) {
    if (!st) return false;

    /* Preserve mtime-cached audit verification if `st` was previously initialized. */
    bool    has_cache        = (st->cache_magic == ROSIE_HUB_STATUS_CACHE_MAGIC);
    bool    prev_present     = has_cache ? st->audit_present : false;
    bool    prev_ok          = has_cache ? st->audit_ok : true;
    size_t  prev_entries     = has_cache ? st->audit_entries : 0u;
    size_t  prev_bad_line    = has_cache ? st->audit_bad_line : 0u;
    int64_t prev_mtime_us    = has_cache ? st->cached_audit_mtime_us : 0;
    char    prev_audit_path[512];
    if (has_cache) {
        rosie_strlcpy(prev_audit_path, st->cached_audit_path, sizeof(prev_audit_path));
    } else {
        prev_audit_path[0] = '\0';
    }

    rosie_hub_status_init(st);

    /* 1. Mirror privacy config flags. */
    if (cfg) {
        st->incognito     = cfg->privacy_incognito;
        st->auto_hush     = cfg->privacy_auto_hush;
        st->quiet_hours   = cfg->privacy_quiet_hours;
        st->idle_lock_min = cfg->privacy_idle_lock_min;
    } else {
        st->auto_hush     = true;
        st->idle_lock_min = 10;
    }

    /* 2. Inspect data directory: speakers.json, audit.jsonl, bridge.token. */
    char *ddir = resolve_rosie_data_dir(data_dir);
    if (ddir && *ddir) {
        /* speakers.json */
        char *spk_path = rosie_fs_join(ddir, "speakers.json");
        if (spk_path && rosie_fs_exists(spk_path)) {
            RosieSpeakerVault vault;
            rosie_spk_vault_init(&vault);
            if (rosie_spk_vault_load(&vault, spk_path)) {
                st->profile_count = vault.count;
                const RosieSpeakerProfile *owner = NULL;
                for (size_t i = 0u; i < vault.count; i++) {
                    if (vault.items[i].role == ROSIE_ROLE_OWNER) {
                        owner = &vault.items[i];
                        break;
                    }
                }
                if (!owner) {
                    for (size_t i = 0u; i < vault.count; i++) {
                        if (rosie_str_ieq(vault.items[i].name, "You") ||
                            rosie_str_ieq(vault.items[i].name, "owner")) {
                            owner = &vault.items[i];
                            break;
                        }
                    }
                }
                if (owner) {
                    st->owner_enrolled = true;
                    rosie_strlcpy(st->owner_name, owner->name, sizeof(st->owner_name));
                    st->owner_role = owner->role;
                }
            }
            rosie_spk_vault_clear(&vault);
        }
        free(spk_path);

        /* audit.jsonl (mtime-cached SHA-256 chain verification) */
        char *audit_path = rosie_fs_join(ddir, "audit.jsonl");
        if (audit_path) {
            if (rosie_fs_exists(audit_path)) {
                st->audit_present = true;
                int64_t mtime_us = rosie_fs_mtime_us(audit_path);
                if (prev_present &&
                    mtime_us > 0 &&
                    mtime_us == prev_mtime_us &&
                    rosie_str_eq(prev_audit_path, audit_path)) {
                    st->audit_ok              = prev_ok;
                    st->audit_entries         = prev_entries;
                    st->audit_bad_line        = prev_bad_line;
                    st->cached_audit_mtime_us = prev_mtime_us;
                    rosie_strlcpy(st->cached_audit_path, audit_path,
                                  sizeof(st->cached_audit_path));
                } else {
                    size_t entries  = 0u;
                    size_t bad_line = 0u;
                    st->audit_ok              = rosie_audit_verify_file(audit_path, &entries, &bad_line);
                    st->audit_entries         = entries;
                    st->audit_bad_line        = bad_line;
                    st->cached_audit_mtime_us = mtime_us;
                    rosie_strlcpy(st->cached_audit_path, audit_path,
                                  sizeof(st->cached_audit_path));
                }
            } else {
                st->audit_present         = false;
                st->audit_ok              = true;
                st->audit_entries         = 0u;
                st->audit_bad_line        = 0u;
                st->cached_audit_mtime_us = 0;
                st->cached_audit_path[0]  = '\0';
            }
            free(audit_path);
        }

        /* bridge.token */
        char *tok_path = NULL;
        if (!data_dir || !*data_dir) {
            const char *env_tok = rosie_env("ROSIE_BRIDGE_TOKEN_PATH");
            if (env_tok && *env_tok) tok_path = rosie_strdup(env_tok);
        }
        if (!tok_path) {
            tok_path = rosie_fs_join(ddir, "bridge.token");
        }
        st->bridge_token_present = token_file_is_nonempty(tok_path);
        free(tok_path);

        /* Unified SQLite v3 knowledge & vault stats (fast read from shared or on-disk DB) */
        RosieDb *sdb = rosie_db_shared();
        RosieDbStats dbs;
        memset(&dbs, 0, sizeof(dbs));
        bool got_dbs = false;
        if (sdb && sdb->handle) {
            got_dbs = rosie_db_get_stats(sdb, &dbs);
        } else {
            char *dbp = rosie_db_default_path(ddir);
            if (dbp && rosie_fs_exists(dbp)) {
                RosieDb tmp_db;
                memset(&tmp_db, 0, sizeof(tmp_db));
                if (rosie_db_open(&tmp_db, dbp)) {
                    got_dbs = rosie_db_get_stats(&tmp_db, &dbs);
                    rosie_db_close(&tmp_db);
                }
            }
            free(dbp);
        }
        if (got_dbs) {
            st->db_ok           = dbs.healthy;
            st->db_schema_ver   = dbs.schema_version;
            st->db_vault_files  = dbs.vault_files;
            st->db_memory_facts = dbs.memory_facts;
            st->db_kg_edges     = dbs.kg_edges;
        }
    }
    free(ddir);

    /* 3. Inspect iot.json (dormant-safe, credentials wiped immediately). */
    RosieIotConfig iot_cfg;
    rosie_iot_config_init(&iot_cfg);
    if (rosie_iot_config_load(iot_path, &iot_cfg)) {
        st->iot_configured   = true;
        st->iot_backend      = iot_cfg.backend;
        st->iot_enabled      = iot_cfg.enabled && (iot_cfg.backend != ROSIE_IOT_BACKEND_OFF);
        st->iot_device_count = iot_cfg.device_count;
    }
    rosie_iot_config_clear(&iot_cfg);

    /* 3b. Inspect live meeting runtime status (`meeting_status.json`). */
    {
        char *rdir = rosie_user_runtime_dir();
        if (rdir && *rdir) {
            char *ms_path = rosie_fs_join3(rdir, "rosie", "meeting_status.json");
            if (ms_path && rosie_fs_exists(ms_path)) {
                char *ms_raw = rosie_fs_read_file(ms_path, NULL);
                if (ms_raw) {
                    bool act = (strstr(ms_raw, "\"active\":true") != NULL ||
                                strstr(ms_raw, "\"active\": true") != NULL);
                    bool sum = (strstr(ms_raw, "\"summarizing\":true") != NULL ||
                                strstr(ms_raw, "\"summarizing\": true") != NULL);
                    bool pzd = (strstr(ms_raw, "\"paused\":true") != NULL ||
                                strstr(ms_raw, "\"paused\": true") != NULL);
                    int64_t el = 0, segs = 0;
                    (void)rosie_json_extract_int64(ms_raw, "elapsed_ms", &el);
                    (void)rosie_json_extract_int64(ms_raw, "segments", &segs);
                    st->meeting_active     = act || sum;
                    st->meeting_paused     = pzd;
                    st->meeting_elapsed_ms = el > 0 ? el : 0;
                    st->meeting_segments   = segs > 0 ? (size_t)segs : 0u;
                    free(ms_raw);
                }
            }
            free(ms_path);
        }
        free(rdir);
    }

    /* 4. Format quiet 1-line status whisper. */
    format_status_whisper(st);
    return true;
}

/* ---------- 4. Portable Vault Directory Helper ---------- */

bool rosie_hub_vault_dir(const char *data_dir, bool shared, char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';

    char *base = resolve_rosie_data_dir(data_dir);
    if (!base || !*base) {
        free(base);
        return false;
    }

    char *dir = rosie_fs_join3(base, "files", shared ? "everyone" : "owner");
    free(base);
    if (!dir || !*dir) {
        free(dir);
        return false;
    }

    bool ok = rosie_fs_mkdir_p(dir);
#ifndef _WIN32
    if (ok) (void)chmod(dir, 0700);
#endif

    size_t len = strlen(dir);
    bool fits = (len < cap);
    if (fits) {
        rosie_strlcpy(out, dir, cap);
    }
    free(dir);
    return ok && fits;
}
