/* Native Linux Live Hybrid Agent Controller Implementation. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "cu/agent_linux.h"
#include "cu/capture_linux.h"
#include "cu/vdisplay_linux.h"
#include "cu/game_input_linux.h"

#include "compositor/compositor.h"
#include "core/rosie_action_bus.h"
#include "core/rosie_base.h"
#include "core/rosie_chat_store.h"
#include "core/rosie_cu_bridge.h"
#include "core/rosie_cu_bridges.h"
#include "core/rosie_cu_cdp.h"
#include "core/rosie_cu_contracts.h"
#include "core/rosie_cu_desktop_ctx.h"
#include "core/rosie_cu_ground.h"
#include "core/rosie_cu_presence.h"
#include "core/rosie_cu_pty.h"
#include "core/rosie_cu_retina.h"
#include "core/rosie_vault_store.h"
#include "core/rosie_vault_ui.h"
#include "core/rosie_sqlite_stores.h"
#include "core/rosie_embedder.h"
#include "core/rosie_kg_extract.h"
#include "core/rosie_cu_term.h"
#include "core/rosie_cu_tiles.h"
#include "core/rosie_cu_tools.h"
#include "core/rosie_cu_tracker.h"
#include "core/rosie_hw.h"
#include "core/rosie_identity.h"
#include "core/rosie_infer.h"
#include "core/rosie_intent.h"
#include "core/rosie_iot.h"
#include "core/rosie_mcp.h"
#include "core/rosie_meeting.h"
#include "core/rosie_memory.h"
#include "core/rosie_os_actions.h"
#include "core/rosie_os_control.h"
#include "core/rosie_os_services.h"
#include "core/rosie_platform_parse.h"
#include "core/rosie_pqc.h"
#include "core/rosie_privacy.h"
#include "core/rosie_runtime.h"
#include "core/rosie_skills.h"
#include "core/rosie_screen.h"
#include "core/rosie_screen_stream.h"
#include "core/rosie_speaker.h"
#include "core/rosie_tts.h"
#include "core/rosie_vault_rag.h"
#include "core/rosie_workflow.h"
#include "core/rosie_workflow_builder.h"
#include "cu/agent_privacy_env.h"
#include "cu/vision_specialist.h"
#include "deliver.h"
#include "llm/llm.h"
#ifdef ROSIE_HAS_MTMD
#include "core/rosie_gemma_ctx.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern const RosieCuRetinaBackend *rosie_cu_retina_backend(void);
extern const RosieCuA11yBackend   *rosie_cu_a11y_backend(void);
extern const RosieCuOcrBackend    *rosie_cu_ocr_backend(void);
extern const RosieCuInputBackend  *rosie_cu_input_backend(void);
extern const RosieCuVisionBackend *rosie_cu_gemma_vision_backend(void);
extern const RosieOsServices      *rosie_os_services(void);

#define WF_MAX_ACTIVE_SLOTS   8
#define AGENT_MAX_BG_THREADS 24
#define AGENT_MAX_UI_IDLES   32

typedef struct {
    bool        active;
    bool        thread_spawned;
    atomic_bool finished;
    pthread_t   th;
    char        slug[64];
    atomic_bool cancel_req;
} WfActiveSlot;

typedef struct {
    bool        used;
    atomic_bool done;
    pthread_t   th;
} AgentBgThreadSlot;

struct RosieLinuxAgent {
    RosieAgent                 *agent;
    VoxConfig                   cfg;
    VoxPaths                    paths;
    RosieLinuxAgentUiCb         ui_cb;
    void                       *ui_userdata;
    pthread_mutex_t             ui_mu;
    guint                       ui_idle_ids[AGENT_MAX_UI_IDLES];
    size_t                      ui_idle_count;
    guint                       brain_sched_idle_id;
    guint                       spec_sched_idle_id;
    bool                        spec_sched_arm;

    const RosieCuRetinaBackend *retina_be;
    RosieCuRetina              *retina;
    bool                        retina_tried;
    /* Universal on-demand Linux live screen capture probe chain (Portal+PW -> Wayland -> X11 SHM) */
    pthread_mutex_t             stream_cap_mu;
    RosieLinuxCapture          *universal_cap;
    RosieLinuxVDisplay         *vdisplay;
    RosieLinuxGameInput        *game_input;
    RosieScreenCaptureBackend   stream_cap_be;
    RosieCuTileEngine           tiles;
    bool                        tiles_inited;
    uint32_t                    tile_frame_seq;

    pthread_mutex_t             perception_mu;
    uint8_t                    *last_rgb;
    int32_t                     last_w;
    int32_t                     last_h;
    int64_t                     last_rgb_us;
    bool                        last_rgb_veiled;
    uint8_t                    *prev_rgb;
    int32_t                     prev_w;
    int32_t                     prev_h;
    RosieSceneGraph             last_scene;
    pthread_mutex_t             ocr_mu;
    const RosieCuOcrBackend    *ocr_be;
    RosieCuOcr                 *ocr;
    bool                        ocr_tried;
    int64_t                     ocr_last_used_us;
    RosieVisionSpecialist      *specialist;
    RosieVisionSpecialist      *brain;
    pthread_mutex_t             infer_mu;
    RosieInferRouter            infer;
    pthread_mutex_t             vram_slot_mu;
    guint                       brain_idle_timer;

    /* Drop B: Unified 10-Tool Active Perception Toolbelt (DRY reuse of rosie_cu_tools.c!) */
    pthread_mutex_t             toolbelt_mu;
    RosieCuToolbelt             toolbelt;
    RosieCuTracker              tracker;
    RosieCuMemory               tb_mem;
    RosieCuExecutor             tb_exec;
    uint8_t                    *tb_rgba;
    size_t                      tb_rgba_cap;
    bool                        tb_inited;

    /* Drop A/C: Sleep-inhibit cookie + persistent UI-JIT, Icon Atlas, Skills & Task Queue paths */
    uint32_t                    sleep_cookie;
    char                        uijit_path[512];
    char                        icon_atlas_path[512];
    char                        skills_dir[512];
    char                        queue_path[512];
    RosieGroundResult           last_ground_res;
    bool                        has_last_ground;
    atomic_bool                 stop_watch;
    atomic_bool                 shutting_down;

    uint32_t                    last_notif_id;
    pthread_mutex_t             cfg_mu;

    /* Milestone 16: Continuous Voice Chat + Isolated Headless Remote Client Chat */
    RosieChatSession            chat;
    RosieChatSession            remote_chat;
    pthread_mutex_t             chat_mu;
    pthread_mutex_t             chat_turn_mu;
    _Atomic uint64_t            chat_cancel_gen;
    RosieLinuxChatUiCb          chat_cb;
    void                       *chat_cb_ud;
    guint                       chat_snap_idle_id;
    RosieLinuxChatStreamTtsCb   chat_stream_tts_cb;
    void                       *chat_stream_tts_ud;
    RosieLinuxCaptureVeilCb     capture_veil_cb;
    void                       *capture_veil_ud;
    RosieRemoteClient          *remote_cli;

    /* Milestone 29: Cross-Session Persistent User Memory (`~/.local/share/rosie/memory.jsonl`) */
    RosieUserMemory             user_mem;
    pthread_mutex_t             user_mem_mu;

    /* Unified Shared SQLite Core (`rosie.sqlite` Schema v2: WAL + FTS5 + ACID durability) */
    RosieDb                     db;
    bool                        db_ready;

    /* Slice 1+2: Server-Centric Lossless Drop-Vault + Hybrid Semantic Embedder (shares `&la->db`!) */
    RosieVaultStore             vault_store;
    RosieEmbedder               embedder;
    bool                        vault_store_ready;

    /* Milestone 17+20: Universal Multi-Bridge Registry (Browser/IDE WS + PTY + MCP + Actionable A11y) */
    RosieCuBridge              *bridge;
    atomic_bool                 bridge_matches_active;
    RosieBridgeRegistry         bridges;
    RosiePtyManager             pty_mgr;
    RosieMcpHub                 mcp_hub;
    RosieCuTermTracker          term_trk;
    char                        term_last_app[96];
    guint                       specialist_idle_timer;

    /* Milestone 21: Native Real-Time Presence (Zero-Copy 5 FPS Stream + Human-Priority Yield) */
    RosieYieldGuard             yield_guard;
    RosieLiveStreamGate         stream_gate;
    pthread_mutex_t             presence_mu;
    pthread_t                   stream_th;
    atomic_bool                 stream_stop;
    bool                        stream_alive;
    uint32_t                    last_click_seq_seen;

    /* Milestone 54+57: Workflow Active Registry & Voice-Driven Workflow Studio Builder */
    WfActiveSlot                active_wfs[WF_MAX_ACTIVE_SLOTS];
    RosieWfBuilder              wf_builder;
    pthread_mutex_t             wf_mu;

    /* Tracked joinable background worker pool (picker, async remote chat, config/VRAM helpers) */
    AgentBgThreadSlot           bg_threads[AGENT_MAX_BG_THREADS];
    pthread_mutex_t             bg_mu;

    /* Milestone 60: Decoupled Meeting Host Callback (live voice & companion control without coupling) */
    RosieLinuxMeetingActiveFn   meeting_active_fn;
    RosieLinuxMeetingHostCb     meeting_action_cb;
    void                       *meeting_host_ud;
    RosieLinuxMeetingSnapJsonCb meeting_snap_cb;
    RosieLinuxMeetingCompOpCb   meeting_comp_op_cb;
    void                       *meeting_comp_ud;

    /* Milestone 64–67: Live Identity, Biometrics, Encryption Key, Scoped Chat Store, IoT & ActionBus */
    pthread_mutex_t             identity_mu;
    pthread_mutex_t             iot_mu;
    RosieSessionAuth            identity;
    bool                        privacy_auto_hush_enabled;
    bool                        privacy_cfg_incognito_last;
    RosieSpeakerVault           spk_vault;
    RosieSpeakerEncoder        *spk_enc;
    char                        spk_vault_path[512];
    int64_t                     spk_vault_mtime_us;
    RosieTurnOutcome            last_outcome;
    bool                        has_last_outcome;
    RosieSpkIdResult            pending_remote_spk;
    int64_t                     pending_remote_spk_ts_ms;
    bool                        pending_remote_spk_valid;
    RosieLinuxPrivacyPolicyCb   policy_cb;
    void                       *policy_cb_ud;
    char                        active_chat_session_id[64];
    char                        active_chat_session_owner[64];
    uint8_t                     enc_key[ROSIE_AES256_KEY_BYTES];
    bool                        has_enc_key;
    RosieOsActions              os_actions;
    RosieOsControl              os_ctrl;
    RosieChatStore              chat_store;
    RosieIotHub                 iot_hub;
    AgentIotRuntime             iot_rt;
    RosieActionBus              action_bus;
    AgentVaultCache             vault_cache;
    bool                        bus_ready;
};

/* ---------- Config Clone, Remote Refcount, Tracked Threads & Perception Helpers ---------- */

static void agent_clone_config(RosieLinuxAgent *la, VoxConfig *dst) {
    memset(dst, 0, sizeof(*dst));
    if (!la) return;
    pthread_mutex_lock(&la->cfg_mu);
    vox_config_clone(dst, &la->cfg);
    pthread_mutex_unlock(&la->cfg_mu);
}

static RosieRemoteClient *agent_ref_remote(RosieLinuxAgent *la) {
    if (!la) return NULL;
    pthread_mutex_lock(&la->cfg_mu);
    RosieRemoteClient *cli = la->remote_cli ? rosie_remote_ref(la->remote_cli) : NULL;
    pthread_mutex_unlock(&la->cfg_mu);
    return cli;
}

typedef struct {
    RosieLinuxAgent *la;
    int              slot;
    void *(*fn)(void *);
    void            *arg;
} AgentBgTrampoline;

static void *agent_bg_trampoline_main(void *raw) {
    AgentBgTrampoline *t = (AgentBgTrampoline *)raw;
    RosieLinuxAgent *la = t->la;
    int slot = t->slot;
    void *(*fn)(void *) = t->fn;
    void *arg = t->arg;
    free(t);
    if (fn) (void)fn(arg);
    if (la && slot >= 0 && slot < AGENT_MAX_BG_THREADS) {
        atomic_store(&la->bg_threads[slot].done, true);
    }
    return NULL;
}

static void agent_reap_bg_threads(RosieLinuxAgent *la) {
    if (!la) return;
    pthread_t to_join[AGENT_MAX_BG_THREADS];
    size_t n_join = 0u;
    pthread_mutex_lock(&la->bg_mu);
    for (int i = 0; i < AGENT_MAX_BG_THREADS; i++) {
        if (la->bg_threads[i].used && atomic_load(&la->bg_threads[i].done)) {
            to_join[n_join++] = la->bg_threads[i].th;
            la->bg_threads[i].used = false;
            atomic_store(&la->bg_threads[i].done, false);
        }
    }
    pthread_mutex_unlock(&la->bg_mu);
    for (size_t i = 0u; i < n_join; i++) {
        (void)pthread_join(to_join[i], NULL);
    }
}

static bool agent_spawn_bg_thread(RosieLinuxAgent *la, void *(*fn)(void *), void *arg) {
    if (!la || !fn || atomic_load(&la->shutting_down)) return false;
    agent_reap_bg_threads(la);

    AgentBgTrampoline *t = (AgentBgTrampoline *)calloc(1u, sizeof(AgentBgTrampoline));
    if (!t) return false;

    pthread_mutex_lock(&la->bg_mu);
    if (atomic_load(&la->shutting_down)) {
        pthread_mutex_unlock(&la->bg_mu);
        free(t);
        return false;
    }
    int slot = -1;
    for (int i = 0; i < AGENT_MAX_BG_THREADS; i++) {
        if (!la->bg_threads[i].used) {
            slot = i;
            la->bg_threads[i].used = true;
            atomic_store(&la->bg_threads[i].done, false);
            break;
        }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&la->bg_mu);
        free(t);
        return false;
    }
    t->la   = la;
    t->slot = slot;
    t->fn   = fn;
    t->arg  = arg;
    int rc = pthread_create(&la->bg_threads[slot].th, NULL, agent_bg_trampoline_main, t);
    if (rc != 0) {
        la->bg_threads[slot].used = false;
        pthread_mutex_unlock(&la->bg_mu);
        free(t);
        return false;
    }
    pthread_mutex_unlock(&la->bg_mu);
    return true;
}

static void agent_join_all_bg_threads(RosieLinuxAgent *la) {
    if (!la) return;
    pthread_t to_join[AGENT_MAX_BG_THREADS];
    size_t n_join = 0u;
    pthread_mutex_lock(&la->bg_mu);
    for (int i = 0; i < AGENT_MAX_BG_THREADS; i++) {
        if (la->bg_threads[i].used) {
            to_join[n_join++] = la->bg_threads[i].th;
            la->bg_threads[i].used = false;
            atomic_store(&la->bg_threads[i].done, false);
        }
    }
    pthread_mutex_unlock(&la->bg_mu);
    for (size_t i = 0u; i < n_join; i++) {
        (void)pthread_join(to_join[i], NULL);
    }
}

static bool agent_copy_last_rgb(RosieLinuxAgent *la,
                                uint8_t **rgb_out,
                                int32_t *w_out,
                                int32_t *h_out,
                                int64_t *ts_us_out,
                                bool *veiled_out) {
    if (rgb_out) *rgb_out = NULL;
    if (w_out) *w_out = 0;
    if (h_out) *h_out = 0;
    if (ts_us_out) *ts_us_out = 0;
    if (veiled_out) *veiled_out = false;
    if (!la) return false;

    pthread_mutex_lock(&la->perception_mu);
    if (!la->last_rgb || la->last_w <= 0 || la->last_h <= 0) {
        pthread_mutex_unlock(&la->perception_mu);
        return false;
    }
    size_t bytes = (size_t)la->last_w * (size_t)la->last_h * 3u;
    uint8_t *copy = NULL;
    if (rgb_out) {
        copy = (uint8_t *)malloc(bytes);
        if (!copy) {
            pthread_mutex_unlock(&la->perception_mu);
            return false;
        }
        memcpy(copy, la->last_rgb, bytes);
        *rgb_out = copy;
    }
    if (w_out) *w_out = la->last_w;
    if (h_out) *h_out = la->last_h;
    if (ts_us_out) *ts_us_out = la->last_rgb_us;
    if (veiled_out) *veiled_out = la->last_rgb_veiled;
    pthread_mutex_unlock(&la->perception_mu);
    return true;
}

static void agent_swap_last_rgb(RosieLinuxAgent *la,
                                uint8_t *new_rgb,
                                int32_t w,
                                int32_t h,
                                bool veiled,
                                bool keep_prev) {
    if (!la || !new_rgb || w <= 0 || h <= 0) {
        free(new_rgb);
        return;
    }
    uint8_t *to_free = NULL;
    pthread_mutex_lock(&la->perception_mu);
    if (keep_prev) {
        to_free       = la->prev_rgb;
        la->prev_rgb  = la->last_rgb;
        la->prev_w    = la->last_w;
        la->prev_h    = la->last_h;
    } else {
        to_free       = la->last_rgb;
    }
    la->last_rgb        = new_rgb;
    la->last_w          = w;
    la->last_h          = h;
    la->last_rgb_us     = rosie_time_monotonic_us();
    la->last_rgb_veiled = veiled;
    pthread_mutex_unlock(&la->perception_mu);
    free(to_free);
}

static void agent_last_app_id(RosieLinuxAgent *la, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!la) return;
    pthread_mutex_lock(&la->perception_mu);
    rosie_strlcpy(out, la->last_scene.app_id, cap);
    pthread_mutex_unlock(&la->perception_mu);
}

static void agent_copy_last_scene(RosieLinuxAgent *la, RosieSceneGraph *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!la) return;
    pthread_mutex_lock(&la->perception_mu);
    *out = la->last_scene;
    pthread_mutex_unlock(&la->perception_mu);
}

static bool agent_privacy_is_hushed_or_incognito(RosieLinuxAgent *la) {
    if (!la) return false;
    bool suppressed = false;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) {
        suppressed = !rosie_privacy_allows_disk_write(&la->identity.privacy);
    }
    pthread_mutex_unlock(&la->identity_mu);
    return suppressed;
}

static size_t lx_format_user_memory(void *ctx, char *out, size_t cap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !out || cap == 0u) return 0u;
    out[0] = '\0';
    if (agent_privacy_is_hushed_or_incognito(la)) return 0u;
    pthread_mutex_lock(&la->user_mem_mu);
    size_t n = rosie_usermem_format_prompt(&la->user_mem, out, cap);
    pthread_mutex_unlock(&la->user_mem_mu);
    return n;
}

/* ---------- Subprocess & JSON Helpers ---------- */

static char *spawn_capture_stdout(const char *const *argv, int *exit_code_out) {
    return agent_spawn_capture_stdout_ex(argv, false, exit_code_out);
}

static char *spawn_hypr_capture_stdout(const char *const *argv, int *exit_code_out) {
    return agent_spawn_capture_stdout_ex(argv, true, exit_code_out);
}

/* ---------- Host Vtable Callbacks ---------- */

static bool lx_list_windows_x11(char *out, size_t cap) {
    const char *argv[] = { "wmctrl", "-lpGx", NULL };
    int rc = -1;
    g_autofree char *raw = spawn_capture_stdout(argv, &rc);
    if (rc != 0 || !raw || !*raw) return false;
    RosiePlatformWindowInfo wins[24];
    uint32_t nw = rosie_platform_parse_wmctrl_list(raw, wins, 24u);
    if (nw == 0u) return false;
    RosieStr s;
    rosie_str_init(&s, 512u);
    uint32_t shown = 0u;
    for (uint32_t i = 0u; i < nw && shown < 14u; i++) {
        if (!wins[i].app_class[0] && !wins[i].title[0]) continue;
        if (rosie_str_ieq(wins[i].app_class, "rosie") || rosie_str_ieq(wins[i].app_class, "rosie-hud")) continue;
        if (wins[i].workspace >= 0) {
            rosie_str_append_fmt(&s, "  - [ws=%d] [%s] %.64s\n",
                                 (int)wins[i].workspace + 1, wins[i].app_class, wins[i].title);
        } else {
            rosie_str_append_fmt(&s, "  - [%s] %.68s\n", wins[i].app_class, wins[i].title);
        }
        shown++;
    }
    rosie_strlcpy(out, s.data ? s.data : "", cap);
    rosie_str_clear(&s);
    return shown > 0u;
}

static bool lx_list_windows(void *ctx, char *out, size_t cap) {
    (void)ctx;
    if (!out || cap == 0) return false;
    out[0] = '\0';
    if (vox_compositor_is_x11()) return lx_list_windows_x11(out, cap);

    const char *argv[] = { "hyprctl", "clients", "-j", NULL };
    g_autofree char *raw = spawn_hypr_capture_stdout(argv, NULL);
    if (!raw || !*raw) return false;

    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, raw, -1, NULL)) return false;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_ARRAY(root)) return false;

    JsonArray *arr = json_node_get_array(root);
    guint n = json_array_get_length(arr);
    /* Include active workspace ID at top of OPEN_WINDOWS so Gemma 4 sees exact workspace state! */
    const char *ws_argv[] = { "hyprctl", "activeworkspace", "-j", NULL };
    g_autofree char *ws_raw = spawn_hypr_capture_stdout(ws_argv, NULL);
    RosieStr s;
    rosie_str_init(&s, 512);
    if (ws_raw && *ws_raw) {
        g_autoptr(JsonParser) wp = json_parser_new();
        if (json_parser_load_from_data(wp, ws_raw, -1, NULL)) {
            JsonNode *wr = json_parser_get_root(wp);
            if (wr && JSON_NODE_HOLDS_OBJECT(wr)) {
                JsonObject *wo = json_node_get_object(wr);
                if (json_object_has_member(wo, "id")) {
                    rosie_str_append_fmt(&s, "  (Current Active Workspace: %lld)\n",
                                         (long long)json_object_get_int_member(wo, "id"));
                }
            }
        }
    }
    guint shown = 0;
    for (guint i = 0; i < n && shown < 14u; i++) {
        JsonObject *obj = json_array_get_object_element(arr, i);
        if (!obj) continue;
        if (json_object_has_member(obj, "mapped") && !json_object_get_boolean_member(obj, "mapped")) {
            continue;
        }
        const char *cls = json_object_has_member(obj, "class")
            ? json_object_get_string_member(obj, "class") : "";
        const char *title = json_object_has_member(obj, "title")
            ? json_object_get_string_member(obj, "title") : "";
        if (!cls || !*cls) continue;
        if (rosie_str_ieq(cls, "rosie") || rosie_str_ieq(cls, "rosie-hud")) continue;
        long long ws_id = -1;
        if (json_object_has_member(obj, "workspace")) {
            JsonObject *wso = json_object_get_object_member(obj, "workspace");
            if (wso && json_object_has_member(wso, "id")) {
                ws_id = (long long)json_object_get_int_member(wso, "id");
            }
        }
        if (ws_id > 0) {
            rosie_str_append_fmt(&s, "  - [ws=%lld] [%s] %.64s\n", ws_id, cls, title ? title : "");
        } else {
            rosie_str_append_fmt(&s, "  - [%s] %.68s\n", cls, title ? title : "");
        }
        shown++;
    }
    rosie_strlcpy(out, s.data ? s.data : "", cap);
    rosie_str_clear(&s);
    return shown > 0;
}

static bool hypr_dispatch_lua_or_legacy(const char *lua_expr, const char *legacy_cmd, const char *legacy_arg) {
    int rc = -1;
    if (lua_expr && *lua_expr) {
        const char *argv_lua[] = { "hyprctl", "dispatch", lua_expr, NULL };
        g_autofree char *out = spawn_hypr_capture_stdout(argv_lua, &rc);
        if (rc == 0) return true;
    }
    if (legacy_cmd && *legacy_cmd) {
        const char *argv_leg[] = { "hyprctl", "dispatch", legacy_cmd, legacy_arg ? legacy_arg : "", NULL };
        g_autofree char *out = spawn_hypr_capture_stdout(argv_leg, &rc);
        if (rc == 0) return true;
    }
    return false;
}

static void lx_yield_note_focus_jump(RosieLinuxAgent *la, uint32_t suppress_ms) {
    if (!la) return;
    pthread_mutex_lock(&la->presence_mu);
    rosie_yield_note_focus_jump(&la->yield_guard, rosie_time_monotonic_us(), suppress_ms);
    pthread_mutex_unlock(&la->presence_mu);
}

static bool lx_switch_workspace(void *ctx, const char *spec) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!spec || !*spec) return false;

    int ws_num = 0;
    const char *rel_lua = NULL;
    const char *rel_leg = NULL;
    char *low = rosie_utf8_tolower(spec);
    if (low) {
        if (strstr(low, "next") || strstr(low, "right") || strstr(low, "sonraki") || strstr(low, "+1")) {
            rel_lua = "m+1";
            rel_leg = "+1";
        } else if (strstr(low, "prev") || strstr(low, "left") || strstr(low, "önceki") || strstr(low, "-1")) {
            rel_lua = "m-1";
            rel_leg = "-1";
        } else {
            const char *p = low;
            while (*p && !(*p >= '0' && *p <= '9')) p++;
            if (*p) {
                int num = atoi(p);
                if (num >= 1 && num <= 20) ws_num = num;
            } else if (strstr(low, "first") || strstr(low, "one") || strstr(low, "bir"))      ws_num = 1;
            else if (strstr(low, "second") || strstr(low, "two") || strstr(low, "iki"))        ws_num = 2;
            else if (strstr(low, "third") || strstr(low, "three") || strstr(low, "üç"))        ws_num = 3;
            else if (strstr(low, "fourth") || strstr(low, "four") || strstr(low, "dört"))      ws_num = 4;
            else if (strstr(low, "fifth") || strstr(low, "five") || strstr(low, "beş"))        ws_num = 5;
        }
        free(low);
    }

    char lua_expr[96] = "";
    char leg_arg[32] = "";
    if (ws_num > 0) {
        snprintf(lua_expr, sizeof(lua_expr), "hl.dsp.focus({ workspace = %d })", ws_num);
        snprintf(leg_arg, sizeof(leg_arg), "%d", ws_num);
    } else if (rel_lua) {
        snprintf(lua_expr, sizeof(lua_expr), "hl.dsp.focus({ workspace = \"%s\" })", rel_lua);
        snprintf(leg_arg, sizeof(leg_arg), "%s", rel_leg);
    } else {
        return false;
    }

    lx_yield_note_focus_jump(la, 800u);
    if (vox_compositor_is_x11()) {
        if (ws_num > 0) {
            char desk[16];
            snprintf(desk, sizeof(desk), "%d", ws_num - 1);
            const char *argv[] = { "wmctrl", "-s", desk, NULL };
            int rc = -1;
            g_autofree char *out = spawn_capture_stdout(argv, &rc);
            return rc == 0;
        }
        return false;
    }
    if (g_getenv("SWAYSOCK")) {
        char cmd[64];
        if (ws_num > 0) snprintf(cmd, sizeof(cmd), "workspace number %d", ws_num);
        else snprintf(cmd, sizeof(cmd), "workspace %s", (rel_leg && rel_leg[0] == '+') ? "next" : "prev");
        const char *argv[] = { "swaymsg", cmd, NULL };
        int rc = -1;
        g_autofree char *out = spawn_capture_stdout(argv, &rc);
        return rc == 0;
    }
    if (g_getenv("NIRI_SOCKET")) {
        if (ws_num > 0) {
            char idx[16];
            snprintf(idx, sizeof(idx), "%d", ws_num);
            const char *argv[] = { "niri", "msg", "action", "focus-workspace", idx, NULL };
            int rc = -1;
            g_autofree char *out = spawn_capture_stdout(argv, &rc);
            return rc == 0;
        }
        const char *act = (rel_leg && rel_leg[0] == '+') ? "focus-workspace-down" : "focus-workspace-up";
        const char *argv[] = { "niri", "msg", "action", act, NULL };
        int rc = -1;
        g_autofree char *out = spawn_capture_stdout(argv, &rc);
        return rc == 0;
    }
    return hypr_dispatch_lua_or_legacy(lua_expr, "workspace", leg_arg);
}

static int score_window_query(const char *qlow, const char *cls, const char *title) {
    char *clow = rosie_utf8_tolower(cls ? cls : "");
    char *tlow = rosie_utf8_tolower(title ? title : "");
    int score = 0;
    if (clow && qlow && rosie_str_eq(clow, qlow)) score = 100;
    else if (clow && qlow && strstr(clow, qlow)) score = 80;
    else if (tlow && qlow && strstr(tlow, qlow)) score = 60;
    else if (qlow && clow && *clow && strstr(qlow, clow)) score = 45;
    else if (qlow && clow && strstr(qlow, "terminal") &&
             (strstr(clow, "kitty") || strstr(clow, "alacritty") || strstr(clow, "foot") ||
              strstr(clow, "wezterm") || strstr(clow, "ghostty") || strstr(clow, "konsole") ||
              strstr(clow, "xterm") || strstr(clow, "gnome-terminal"))) score = 70;
    else if (qlow && clow && strstr(qlow, "browser") &&
             (strstr(clow, "firefox") || strstr(clow, "chrom") || strstr(clow, "brave") || strstr(clow, "zen"))) score = 70;
    else if (qlow && clow && (strstr(qlow, "editor") || strstr(qlow, "vscode")) &&
             (strstr(clow, "code") || strstr(clow, "cursor") || strstr(clow, "zed"))) score = 70;
    free(clow);
    free(tlow);
    return score;
}

static bool lx_focus_window_x11(RosieLinuxAgent *la, const char *query) {
    const char *argv[] = { "wmctrl", "-lpGx", NULL };
    int rc = -1;
    g_autofree char *raw = spawn_capture_stdout(argv, &rc);
    if (rc != 0 || !raw || !*raw) return false;
    RosiePlatformWindowInfo wins[32];
    uint32_t nw = rosie_platform_parse_wmctrl_list(raw, wins, 32u);
    char *qlow = rosie_utf8_tolower(query);
    char best_id[32] = "";
    int best_sc = 0;
    for (uint32_t i = 0u; i < nw; i++) {
        int sc = score_window_query(qlow, wins[i].app_class, wins[i].title);
        if (sc > best_sc) {
            best_sc = sc;
            rosie_strlcpy(best_id, wins[i].win_id, sizeof(best_id));
        }
    }
    free(qlow);
    if (!best_id[0]) return false;
    lx_yield_note_focus_jump(la, 800u);
    const char *act[] = { "wmctrl", "-i", "-a", best_id, NULL };
    g_autofree char *out = spawn_capture_stdout(act, &rc);
    return rc == 0;
}

static bool lx_focus_window(void *ctx, const char *query) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!query || !*query) return false;
    if (vox_compositor_is_x11()) return lx_focus_window_x11(la, query);
    if (g_getenv("SWAYSOCK")) {
        char cmd[128];
        snprintf(cmd, sizeof(cmd), "[app_id=\"(?i)%s\"] focus", query);
        const char *sargv[] = { "swaymsg", cmd, NULL };
        int rc = -1;
        lx_yield_note_focus_jump(la, 800u);
        g_autofree char *out = spawn_capture_stdout(sargv, &rc);
        return rc == 0;
    }

    const char *argv[] = { "hyprctl", "clients", "-j", NULL };
    g_autofree char *raw = spawn_hypr_capture_stdout(argv, NULL);
    if (!raw || !*raw) return false;

    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, raw, -1, NULL)) return false;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_ARRAY(root)) return false;

    char *qlow = rosie_utf8_tolower(query);
    JsonArray *arr = json_node_get_array(root);
    guint n = json_array_get_length(arr);
    char best_addr[64] = "";
    int best_score = 0;
    int64_t best_area = -1;
    bool wants_pip = (qlow && (strstr(qlow, "picture") != NULL || strstr(qlow, "pip") != NULL));

    for (guint i = 0; i < n; i++) {
        JsonObject *obj = json_array_get_object_element(arr, i);
        if (!obj) continue;
        const char *addr = json_object_has_member(obj, "address")
            ? json_object_get_string_member(obj, "address") : "";
        const char *cls = json_object_has_member(obj, "class")
            ? json_object_get_string_member(obj, "class") : "";
        const char *title = json_object_has_member(obj, "title")
            ? json_object_get_string_member(obj, "title") : "";
        if (!addr || !*addr) continue;

        int score = score_window_query(qlow, cls, title);
        if (score <= 0) continue;

        /* Prefer real main windows over floating helper/Picture-in-Picture overlays! */
        bool is_floating = json_object_has_member(obj, "floating") &&
                           json_object_get_boolean_member(obj, "floating");
        bool is_pip = false;
        if (!wants_pip && title && *title) {
            char *tlo = rosie_utf8_tolower(title);
            if (tlo) {
                is_pip = (strstr(tlo, "picture-in-picture") != NULL ||
                          strstr(tlo, "picture in picture") != NULL ||
                          strstr(tlo, "resim içinde resim") != NULL);
                free(tlo);
            }
        }
        if (is_pip) score = score > 2 ? score - 2 : 1;
        else if (is_floating && !wants_pip) score = score > 1 ? score - 1 : 1;

        int64_t area = 0;
        if (json_object_has_member(obj, "size")) {
            JsonArray *sz = json_object_get_array_member(obj, "size");
            if (sz && json_array_get_length(sz) >= 2) {
                area = json_array_get_int_element(sz, 0) * json_array_get_int_element(sz, 1);
            }
        }
        if (score > best_score || (score == best_score && area > best_area)) {
            best_score = score;
            best_area = area;
            rosie_strlcpy(best_addr, addr, sizeof(best_addr));
        }
    }
    free(qlow);

    if (!best_addr[0]) return false;
    char lua_expr[128];
    char target[80];
    snprintf(lua_expr, sizeof(lua_expr), "hl.dsp.focus({ window = \"address:%s\" })", best_addr);
    snprintf(target, sizeof(target), "address:%s", best_addr);
    lx_yield_note_focus_jump(la, 800u);
    return hypr_dispatch_lua_or_legacy(lua_expr, "focuswindow", target);
}

static bool lx_open_app(void *ctx, const char *app_cmd) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!app_cmd || !*app_cmd) return false;
    gchar **argv = NULL;
    if (!g_shell_parse_argv(app_cmd, NULL, &argv, NULL) || !argv || !argv[0]) {
        g_strfreev(argv);
        return false;
    }
    lx_yield_note_focus_jump(la, 1600u);
    GError *err = NULL;
    gboolean ok = g_spawn_async(NULL, argv, NULL,
                                G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                NULL, NULL, NULL, &err);
    if (err) g_error_free(err);
    g_strfreev(argv);
    return ok == TRUE;
}

static void lx_focus_connected_browser_if_needed(RosieLinuxAgent *la);

static bool lx_open_url(void *ctx, const char *url) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!url || !*url) return false;
    if (!rosie_str_starts_with(url, "http://") && !rosie_str_starts_with(url, "https://")) {
        return false;
    }
    lx_yield_note_focus_jump(la, 1800u);

    /* Universal Bridge-First URL Opening: if a browser is ALREADY running and connected to
     * Rosie's Semantic UI Bridge (even on another workspace!), open a clean new tab inside it
     * and focus that browser window instead of spawning a second/different default browser! */
    if (la && la->bridge && rosie_cu_bridge_connected(la->bridge)) {
        if (rosie_cu_bridge_new_tab(la->bridge, url, 1500)) {
            lx_focus_connected_browser_if_needed(la);
            return true;
        }
    }

    /* Prefer opening a new tab inside the ALREADY-ACTIVE browser (e.g. Firefox on workspace 2)
     * instead of spawning a completely different default browser via xdg-open! */
    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    const char *browser_bin = NULL;
    const char *tab_flag    = NULL;
    if (wctx.app_class && *wctx.app_class) {
        char *cl = rosie_utf8_tolower(wctx.app_class);
        if (cl) {
            if (strstr(cl, "firefox"))       { browser_bin = "firefox";        tab_flag = "--new-tab"; }
            else if (strstr(cl, "zen"))      { browser_bin = "zen-browser";    tab_flag = "--new-tab"; }
            else if (strstr(cl, "chromium")) { browser_bin = "chromium";       tab_flag = "--new-tab"; }
            else if (strstr(cl, "chrome"))   { browser_bin = "google-chrome";  tab_flag = "--new-tab"; }
            else if (strstr(cl, "brave"))    { browser_bin = "brave";          tab_flag = "--new-tab"; }
            free(cl);
        }
    }
    vox_compositor_clear(&wctx);

    GError *err = NULL;
    if (browser_bin) {
        const char *bargv[] = { browser_bin, tab_flag, url, NULL };
        gboolean ok = g_spawn_async(NULL, (char **)bargv, NULL,
                                    G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                    NULL, NULL, NULL, &err);
        if (err) { g_error_free(err); err = NULL; }
        if (ok == TRUE) return true;
    }

    const char *argv[] = { "xdg-open", url, NULL };
    gboolean ok = g_spawn_async(NULL, (char **)argv, NULL,
                                G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                NULL, NULL, NULL, &err);
    if (err) g_error_free(err);
    return ok == TRUE;
}

static bool lx_read_clipboard(void *ctx, char *out, size_t cap) {
    (void)ctx;
    if (!out || cap == 0) return false;
    out[0] = '\0';
    char hush_reason[64] = "";
    if (agent_active_window_is_sensitive(hush_reason, sizeof(hush_reason))) {
        fprintf(stderr, "rosie-privacy: auto-hush active (%s) — blocking clipboard read\n",
                hush_reason[0] ? hush_reason : "sensitive window");
        return false;
    }
    g_autofree char *s = vox_deliver_read_selection();
    if (!s || !*s) return false;
    rosie_strlcpy(out, s, cap);
    rosie_str_trim_inplace(out);
    for (char *p = out; *p; p++) {
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    }
    return out[0] != '\0';
}

static bool lx_run_shell(void *ctx, const char *cmd, char *out, size_t cap, int *exit_code_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (exit_code_out) *exit_code_out = -1;
    if (!cmd || !*cmd || !out || cap == 0u) return false;
    out[0] = '\0';

    /* Process-group isolated non-blocking shell runner:
     *   - Runs `/bin/sh -c <cmd>` in its own process group (`setpgid`) with stdin=/dev/null.
     *   - Immune to pipe-inheriting forked daemons (e.g., `xclip`, `wl-copy`, `xdg-open`, `&`):
     *     returns as soon as `/bin/sh` exits + buffered output flushes (~50 ms) instead of hanging!
     *   - Hard 8 s wall-clock timeout AND instant <50 ms cancel on `la->stop_watch` (`kill(-pid)`). */
    int pfd[2] = { -1, -1 };
    if (pipe2(pfd, O_CLOEXEC) != 0) return false;

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return false;
    }
    if (pid == 0) {
        (void)setpgid(0, 0);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            (void)dup2(devnull, STDIN_FILENO);
            close(devnull);
        }
        (void)dup2(pfd[1], STDOUT_FILENO);
        (void)dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }

    (void)setpgid(pid, pid);
    close(pfd[1]);
    int fl = fcntl(pfd[0], F_GETFL, 0);
    if (fl >= 0) (void)fcntl(pfd[0], F_SETFL, fl | O_NONBLOCK);

    size_t len = 0u;
    int status = 0;
    bool child_exited = false;
    bool timed_out = false;
    bool pipe_eof = false;
    int64_t deadline_us = rosie_time_monotonic_us() + 8000000LL;
    int64_t exit_drain_us = 0;

    for (;;) {
        int64_t now = rosie_time_monotonic_us();
        if (la && atomic_load(&la->stop_watch)) {
            timed_out = true;
            break;
        }
        if (!child_exited && now >= deadline_us) {
            timed_out = true;
            break;
        }
        if (child_exited && (pipe_eof || now >= exit_drain_us)) {
            break;
        }

        if (!pipe_eof) {
            struct pollfd pf = { .fd = pfd[0], .events = POLLIN };
            int pr = poll(&pf, 1, 50);
            if (pr > 0) {
                char tmp[512];
                for (;;) {
                    ssize_t nr = read(pfd[0], tmp, sizeof(tmp));
                    if (nr > 0) {
                        if (len + 1u < cap) {
                            size_t take = (size_t)nr;
                            if (len + take >= cap) take = cap - 1u - len;
                            memcpy(out + len, tmp, take);
                            len += take;
                            out[len] = '\0';
                        }
                    } else if (nr == 0) {
                        pipe_eof = true;
                        break;
                    } else {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                        if (errno == EINTR) continue;
                        pipe_eof = true;
                        break;
                    }
                }
            }
        } else {
            rosie_sleep_ms(15);
        }

        if (!child_exited) {
            pid_t wr;
            do {
                wr = waitpid(pid, &status, WNOHANG);
            } while (wr < 0 && errno == EINTR);
            if (wr == pid) {
                child_exited = true;
                exit_drain_us = rosie_time_monotonic_us() + 60000LL; /* 60 ms flush for trailing bytes */
            } else if (wr < 0) {
                child_exited = true;
                break;
            }
        }
    }

    close(pfd[0]);
    if (timed_out || !child_exited) {
        (void)kill(-pid, SIGKILL);
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        if (exit_code_out) *exit_code_out = 124;
        if (!out[0]) rosie_strlcpy(out, "(command timed out or cancelled)", cap);
        return false;
    }

    int rc = WIFEXITED(status) ? WEXITSTATUS(status) : 128;
    if (exit_code_out) *exit_code_out = rc;
    rosie_str_trim_inplace(out);
    for (char *p = out; *p; p++) {
        if (*p == '\n' || *p == '\r') *p = ' ';
    }
    return rc == 0;
}

static bool load_png_to_rgb888(const char *path, uint8_t **rgb_out, int32_t *w_out, int32_t *h_out) {
    g_autoptr(GdkPixbuf) pb = gdk_pixbuf_new_from_file(path, NULL);
    if (!pb) return false;
    int w = gdk_pixbuf_get_width(pb);
    int h = gdk_pixbuf_get_height(pb);
    int ch = gdk_pixbuf_get_n_channels(pb);
    int stride = gdk_pixbuf_get_rowstride(pb);
    const guchar *src = gdk_pixbuf_get_pixels(pb);
    if (w <= 0 || h <= 0 || ch < 3 || !src) return false;
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3u);
    if (!rgb) return false;
    for (int y = 0; y < h; y++) {
        const guchar *row = src + (size_t)y * (size_t)stride;
        uint8_t *dst = rgb + (size_t)y * (size_t)w * 3u;
        if (ch == 3) {
            memcpy(dst, row, (size_t)w * 3u);
        } else {
            for (int x = 0; x < w; x++) {
                dst[x * 3 + 0] = row[x * ch + 0];
                dst[x * 3 + 1] = row[x * ch + 1];
                dst[x * 3 + 2] = row[x * ch + 2];
            }
        }
    }
    *rgb_out = rgb;
    *w_out = (int32_t)w;
    *h_out = (int32_t)h;
    return true;
}

static bool spawn_quiet_capture(const char *const *argv) {
    gint status = 0;
    GError *err = NULL;
    gboolean ok = g_spawn_sync(NULL, (char **)argv, NULL,
                               G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                               NULL, NULL, NULL, NULL, &status, &err);
    if (err) g_error_free(err);
    return ok == TRUE && status == 0;
}

static bool capture_rgb_via_png_tools(const char *const *const *cmds, size_t n_cmds,
                                      const char *png_path,
                                      uint8_t **rgb_out, int32_t *w_out, int32_t *h_out) {
    for (size_t i = 0u; i < n_cmds; i++) {
        if (spawn_quiet_capture(cmds[i])) {
            bool ok = load_png_to_rgb888(png_path, rgb_out, w_out, h_out);
            unlink(png_path);
            if (ok) {
                char post_reason[64] = "";
                if (agent_active_window_is_sensitive(post_reason, sizeof(post_reason))) {
                    size_t nbytes = (size_t)(*w_out) * (size_t)(*h_out) * 3u;
                    if (*rgb_out) rosie_secure_zero(*rgb_out, nbytes);
                    free(*rgb_out);
                    *rgb_out = NULL;
                    *w_out = 0;
                    *h_out = 0;
                    fprintf(stderr, "rosie-privacy: auto-hush active post-capture (%s) — discarding frame\n",
                            post_reason[0] ? post_reason : "sensitive window");
                    return false;
                }
                return true;
            }
        }
    }
    unlink(png_path);
    return false;
}

static bool capture_rgb_via_grim(uint8_t **rgb_out, int32_t *w_out, int32_t *h_out) {
    char hush_reason[64] = "";
    if (agent_active_window_is_sensitive(hush_reason, sizeof(hush_reason))) {
        fprintf(stderr, "rosie-privacy: auto-hush active (%s) — blocking screen capture\n",
                hush_reason[0] ? hush_reason : "sensitive window");
        return false;
    }
    char rt_dir[256] = "";
    if (!agent_secure_runtime_dir(rt_dir, sizeof(rt_dir))) return false;
    if (vox_compositor_is_x11()) {
        g_autofree char *png_path = g_build_filename(rt_dir, "rosie-agent-frame.png", NULL);
        const char *maim_cmd[]   = { "maim", png_path, NULL };
        const char *scrot_cmd[]  = { "scrot", "-o", png_path, NULL };
        const char *import_cmd[] = { "import", "-window", "root", png_path, NULL };
        const char *const *cmds[3] = { maim_cmd, scrot_cmd, import_cmd };
        return capture_rgb_via_png_tools(cmds, 3u, png_path, rgb_out, w_out, h_out);
    }

    /* Fast Wayland wlroots path: tmpfs PPM avoids PNG compression (~15 ms) */
    g_autofree char *ppm_path = g_build_filename(rt_dir, "rosie-agent-frame.ppm", NULL);
    const char *argv[] = { "grim", "-t", "ppm", ppm_path, NULL };
    if (!spawn_quiet_capture(argv)) {
        /* Fallback for KDE Plasma Wayland (`spectacle`) and GNOME Wayland (`gnome-screenshot`) */
        g_autofree char *png_path = g_build_filename(rt_dir, "rosie-agent-frame.png", NULL);
        const char *spec_cmd[]  = { "spectacle", "-b", "-n", "-o", png_path, NULL };
        const char *gnome_cmd[] = { "gnome-screenshot", "-f", png_path, NULL };
        const char *const *cmds[2] = { spec_cmd, gnome_cmd };
        return capture_rgb_via_png_tools(cmds, 2u, png_path, rgb_out, w_out, h_out);
    }

    size_t len = 0;
    char *buf = rosie_fs_read_file(ppm_path, &len);
    unlink(ppm_path);
    if (!buf || len < 16u || buf[0] != 'P' || buf[1] != '6') {
        free(buf);
        return false;
    }

    /* Parse P6 header: P6 <w> <h> <maxval>\n<RGB bytes> */
    const uint8_t *p = (const uint8_t *)buf + 2;
    const uint8_t *end = (const uint8_t *)buf + len;
    int vals[3] = { 0, 0, 0 };
    for (int k = 0; k < 3; k++) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '#')) {
            if (*p == '#') { while (p < end && *p != '\n') p++; }
            else p++;
        }
        int v = 0;
        while (p < end && *p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
        vals[k] = v;
    }
    if (p < end) p++; /* single whitespace byte after maxval */
    int32_t w = vals[0], h = vals[1];
    size_t need = (size_t)w * (size_t)h * 3u;
    if (w <= 0 || h <= 0 || vals[2] != 255 || (size_t)(end - p) < need) {
        free(buf);
        return false;
    }
    uint8_t *rgb = (uint8_t *)malloc(need);
    if (!rgb) { free(buf); return false; }
    memcpy(rgb, p, need);
    free(buf);
    /* Post-capture Auto-Hush TOCTOU guard: discard & scrub frame if focus switched to a sensitive window. */
    if (agent_active_window_is_sensitive(hush_reason, sizeof(hush_reason))) {
        rosie_secure_zero(rgb, need);
        free(rgb);
        fprintf(stderr, "rosie-privacy: auto-hush active post-capture (%s) — discarding frame\n",
                hush_reason[0] ? hush_reason : "sensitive window");
        return false;
    }
    *rgb_out = rgb;
    *w_out = w;
    *h_out = h;
    return true;
}

/* Capture the 100% unobstructed desktop WITHOUT Rosie's own HUD overlays:
 * briefly sets Rosie's visible GTK4 layer-shell overlays transparent (opacity 0.0 -> zero pixels,
 * zero Hyprland blur under ignore_alpha, zero focus loss), captures the full screen, and restores
 * them immediately. Zero black-box masking, zero cropped HUD strip, portable across compositors! */
static bool capture_rgb_veiled(RosieLinuxAgent *la, uint8_t **rgb_out, int32_t *w_out, int32_t *h_out) {
    char hush_reason[64] = "";
    if (agent_active_window_is_sensitive(hush_reason, sizeof(hush_reason))) {
        fprintf(stderr, "rosie-privacy: auto-hush active (%s) — blocking veiled screen capture\n",
                hush_reason[0] ? hush_reason : "sensitive window");
        return false;
    }
    RosieLinuxCaptureVeilCb veil_cb = NULL;
    void                   *veil_ud = NULL;
    if (la) {
        pthread_mutex_lock(&la->cfg_mu);
        veil_cb = la->capture_veil_cb;
        veil_ud = la->capture_veil_ud;
        pthread_mutex_unlock(&la->cfg_mu);
    }
    bool veiled_any = false;
    if (veil_cb) {
        veiled_any = veil_cb(true, veil_ud);
        if (veiled_any) {
            /* Allow GTK4 + Wayland compositor 3-4 frames (~45 ms) after display sync to present
             * the fully transparent frame before grim captures! */
            rosie_sleep_ms(45);
        }
    }
    bool ok = capture_rgb_via_grim(rgb_out, w_out, h_out);
    if (veiled_any) {
        (void)veil_cb(false, veil_ud);
    }
    return ok;
}

static bool lx_capture_scene(void *ctx, RosieSceneGraph *scene_out, uint32_t *changed_tiles_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !scene_out) return false;
    if (changed_tiles_out) *changed_tiles_out = 0u;

    /* 1) Active window class & title (instant < 5 ms) */
    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    if (wctx.app_class) rosie_strlcpy(scene_out->app_id, wctx.app_class, sizeof(scene_out->app_id));
    if (wctx.title)     rosie_strlcpy(scene_out->title, wctx.title, sizeof(scene_out->title));
    vox_compositor_clear(&wctx);

    char hush_reason[64] = "";
    if (rosie_privacy_is_sensitive_window(scene_out->app_id, scene_out->title, hush_reason, sizeof(hush_reason))) {
        fprintf(stderr, "rosie-privacy: auto-hush active (%s) — blocking scene capture\n",
                hush_reason[0] ? hush_reason : "sensitive window");
        return false;
    }

    /* 2) Live AT-SPI2 focused window interactive controls */
    const RosieCuA11yBackend *a11y = rosie_cu_a11y_backend();
    if (a11y && a11y->snapshot_focused) {
        (void)a11y->snapshot_focused(scene_out, 48u);
    }

    /* 2b) Milestone 17+37: Universal Semantic UI Bridge (DOM/Electron/Editor) when connected
     * AND identity-matched to the currently focused OS window (prevents cross-browser poisoning)! */
    atomic_store(&la->bridge_matches_active, false);
    if (la->bridge && !rosie_cu_app_is_terminal(scene_out->app_id)) {
        if (rosie_cu_bridge_connected(la->bridge)) {
            uint32_t before_n = scene_out->n_nodes;
            bool brok = rosie_cu_bridge_observe(la->bridge, scene_out, 700);
            if (brok && agent_url_is_sensitive(scene_out->url)) {
                scene_out->url[0] = '\0';
                scene_out->n_nodes = 0u;
                atomic_store(&la->bridge_matches_active, false);
                fprintf(stderr, "rosie-privacy: auto-hush sensitive URL — blocking bridge scene\n");
                return false;
            }
            atomic_store(&la->bridge_matches_active, brok);
            if (agent_debug_logs_enabled()) {
                char red_url[96] = "";
                agent_redact_snippet(scene_out->url, red_url, sizeof(red_url));
                fprintf(stderr, "rosie-agent: bridge observe (%s) -> ok=%d elems=+%u url=%.80s\n",
                        scene_out->app_id[0] ? scene_out->app_id : "?", brok ? 1 : 0,
                        scene_out->n_nodes > before_n ? (scene_out->n_nodes - before_n) : 0u,
                        red_url);
            } else {
                fprintf(stderr, "rosie-agent: bridge observe (%s) -> ok=%d elems=+%u\n",
                        scene_out->app_id[0] ? scene_out->app_id : "?", brok ? 1 : 0,
                        scene_out->n_nodes > before_n ? (scene_out->n_nodes - before_n) : 0u);
            }
            fflush(stderr);
        } else {
            fprintf(stderr, "rosie-agent: bridge NOT connected (app=%s)\n",
                    scene_out->app_id[0] ? scene_out->app_id : "?");
            fflush(stderr);
        }
    }

    /* 3) Perceptual screen capture + Vulkan/C17 tile diff (for deterministic no-op loop guard!) */
    bool got_frame = false;
    uint8_t *retina_rgb = NULL;
    int32_t retina_w = 0, retina_h = 0;

    pthread_mutex_lock(&la->presence_mu);
    if (!la->retina_tried) {
        la->retina_tried = true;
        la->retina_be = rosie_cu_retina_backend();
        if (la->retina_be && la->retina_be->create) {
            la->retina = la->retina_be->create();
        }
    }
    if (la->retina && la->retina_be && la->retina_be->acquire_tiles) {
        RosieCuFrameMeta meta;
        memset(&meta, 0, sizeof(meta));
        RosieCuTileHash *hashes = (RosieCuTileHash *)calloc(4096u, sizeof(RosieCuTileHash));
        if (hashes) {
            uint32_t nt = la->retina_be->acquire_tiles(la->retina, 60u, &meta, hashes, 4096u);
            if (nt > 0u && meta.width > 0 && meta.height > 0) {
                la->stream_gate.zero_copy_supported = true;
                if (!la->tiles_inited || la->tiles.width != meta.width || la->tiles.height != meta.height) {
                    if (la->tiles_inited) rosie_cu_tiles_free(&la->tiles);
                    la->tiles_inited = rosie_cu_tiles_init(&la->tiles, meta.width, meta.height);
                }
                if (la->tiles_inited) {
                    rosie_cu_tiles_update(&la->tiles, &meta, hashes, nt);
                    uint32_t meaningful = la->tiles.n_dirty > la->tiles.n_cyclic
                        ? (la->tiles.n_dirty - la->tiles.n_cyclic) : 0u;
                    if (changed_tiles_out) {
                        *changed_tiles_out = (la->tile_frame_seq == 0u) ? 1u : meaningful;
                    }
                    la->tile_frame_seq++;
                    rosie_stream_gate_note_frame(&la->stream_gate, rosie_time_monotonic_us(),
                                                 meaningful, (RosieCuRect){ 0, 0, meta.width, meta.height });
                }
                /* Refresh RGB snapshot for optional visual fallback */
                RosieCuRoiImage roi = {0};
                RosieCuRect full = { 0, 0, meta.width, meta.height };
                if (la->retina_be->read_roi_rgba(la->retina, full, &roi) && roi.rgba) {
                    size_t npix = (size_t)roi.width * (size_t)roi.height;
                    uint8_t *rgb = (uint8_t *)malloc(npix * 3u);
                    if (rgb) {
                        for (int32_t y = 0; y < roi.height; y++) {
                            const uint8_t *src = roi.rgba + (size_t)y * (size_t)roi.stride;
                            uint8_t *dst = rgb + (size_t)y * (size_t)roi.width * 3u;
                            for (int32_t x = 0; x < roi.width; x++) {
                                dst[x * 3 + 0] = src[x * 4 + 0];
                                dst[x * 3 + 1] = src[x * 4 + 1];
                                dst[x * 3 + 2] = src[x * 4 + 2];
                            }
                        }
                        retina_rgb = rgb;
                        retina_w   = roi.width;
                        retina_h   = roi.height;
                        got_frame  = true;
                    }
                    rosie_cu_roi_clear(&roi);
                }
            }
            free(hashes);
        }
    }
    pthread_mutex_unlock(&la->presence_mu);

    if (got_frame && retina_rgb) {
        if (agent_active_window_is_sensitive(hush_reason, sizeof(hush_reason))) {
            rosie_secure_zero(retina_rgb, (size_t)retina_w * (size_t)retina_h * 3u);
            free(retina_rgb);
            return false;
        }
        agent_swap_last_rgb(la, retina_rgb, retina_w, retina_h, false, false);
    }

    if (!got_frame) {
        uint8_t *rgb = NULL;
        int32_t w = 0, h = 0;
        if (capture_rgb_via_grim(&rgb, &w, &h)) {
            uint32_t diff_cnt = 1u;
            pthread_mutex_lock(&la->perception_mu);
            if (la->last_rgb && la->last_w == w && la->last_h == h) {
                diff_cnt = 0u;
                /* Fast strided perceptual delta check across 64px blocks */
                for (int32_t y = 16; y < h; y += 32) {
                    for (int32_t x = 16; x < w; x += 32) {
                        size_t off = ((size_t)y * (size_t)w + (size_t)x) * 3u;
                        int d = abs((int)rgb[off] - (int)la->last_rgb[off]) +
                                abs((int)rgb[off + 1] - (int)la->last_rgb[off + 1]) +
                                abs((int)rgb[off + 2] - (int)la->last_rgb[off + 2]);
                        if (d > 24) diff_cnt++;
                    }
                }
            }
            uint8_t *old_rgb = la->last_rgb;
            la->last_rgb        = rgb;
            la->last_w          = w;
            la->last_h          = h;
            la->last_rgb_us     = rosie_time_monotonic_us();
            la->last_rgb_veiled = false;
            pthread_mutex_unlock(&la->perception_mu);
            free(old_rgb);
            if (changed_tiles_out) *changed_tiles_out = diff_cnt;
        }
    }

    pthread_mutex_lock(&la->perception_mu);
    la->last_scene = *scene_out;
    pthread_mutex_unlock(&la->perception_mu);
    return true;
}

static void ensure_ocr_init_locked(RosieLinuxAgent *la);

static size_t lx_propose_text_candidates(void *ctx,
                                         const uint8_t *screen_rgb, int32_t W, int32_t H,
                                         const char *instruction,
                                         float *xs_out, float *ys_out, size_t max_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la) return 0u;
    pthread_mutex_lock(&la->cfg_mu);
    bool use_ocr = la->cfg.agent_ocr_enabled;
    pthread_mutex_unlock(&la->cfg_mu);
    if (!use_ocr) return 0u;
    pthread_mutex_lock(&la->ocr_mu);
    ensure_ocr_init_locked(la);
    size_t n = (la->ocr && la->ocr_be)
        ? rosie_cu_ocr_propose_candidates(la->ocr_be, la->ocr, screen_rgb, W, H, instruction, xs_out, ys_out, max_out)
        : 0u;
    pthread_mutex_unlock(&la->ocr_mu);
    return n;
}

static size_t lx_find_text_anchors(void *ctx, const uint8_t *screen_rgb, int32_t W, int32_t H,
                                   const char *instruction,
                                   RosieCuTextAnchor *anchors_out, size_t max_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la) return 0u;
    pthread_mutex_lock(&la->ocr_mu);
    ensure_ocr_init_locked(la);
    size_t n = (la->ocr && la->ocr_be)
        ? rosie_cu_ocr_find_anchors(la->ocr_be, la->ocr, screen_rgb, W, H, instruction, anchors_out, max_out)
        : 0u;
    pthread_mutex_unlock(&la->ocr_mu);
    return n;
}

#ifdef ROSIE_HAS_MTMD
/* Co-resident generalist (`Gemma 4 E4B`) 4-primitive geometric router (~60-80ms via KV prefix cache, 0 extra VRAM). */
static bool lx_route_geometry(void *ctx, const char *sys_prompt, const char *instruction,
                              char *plan_json_out, size_t out_cap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !sys_prompt || !instruction || !plan_json_out || out_cap < 16u) return false;
    VoxConfig cfg_copy;
    agent_clone_config(la, &cfg_copy);
    cfg_copy.llm_disable_thinking = true;
    char *resp = rosie_gemma_generate_text(&cfg_copy, sys_prompt, instruction, 0.0f, 72, NULL, NULL);
    vox_config_clear(&cfg_copy);
    if (!resp) return false;
    rosie_strlcpy(plan_json_out, resp, out_cap);
    free(resp);
    return plan_json_out[0] != '\0';
}
#endif

static bool lx_hover_probe(void *ctx, const char *app_id, int32_t x, int32_t y,
                           RosieHoverProbeResult *res_out);
static void ensure_toolbelt_init_locked(RosieLinuxAgent *la);

static bool lx_visual_ground(void *ctx, const char *visual_query, int32_t *x_out, int32_t *y_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !visual_query || !*visual_query || !x_out || !y_out) return false;
    pthread_mutex_lock(&la->perception_mu);
    la->has_last_ground = false;
    memset(&la->last_ground_res, 0, sizeof(la->last_ground_res));
    pthread_mutex_unlock(&la->perception_mu);

    /* Reuse fresh (< 300ms) already-veiled frame; otherwise capture full unobstructed desktop
     * with Rosie's own HUD overlays briefly veiled so Rosie sees 100% of the screen without herself! */
    uint8_t *vis_rgb = NULL;
    int32_t vis_w = 0, vis_h = 0;
    int64_t last_ts = 0;
    bool last_veiled = false;
    bool have_cached = agent_copy_last_rgb(la, &vis_rgb, &vis_w, &vis_h, &last_ts, &last_veiled);
    int64_t frame_age_us = rosie_time_monotonic_us() - last_ts;
    if (!have_cached || !last_veiled || frame_age_us > 300000) {
        uint8_t *fresh_rgb = NULL;
        int32_t fw = 0, fh = 0;
        if (capture_rgb_veiled(la, &fresh_rgb, &fw, &fh) && fresh_rgb && fw > 0 && fh > 0) {
            size_t fbytes = (size_t)fw * (size_t)fh * 3u;
            uint8_t *dup = (uint8_t *)malloc(fbytes);
            if (dup) {
                memcpy(dup, fresh_rgb, fbytes);
                agent_swap_last_rgb(la, fresh_rgb, fw, fh, true, false);
                free(vis_rgb);
                vis_rgb = dup;
                vis_w = fw;
                vis_h = fh;
            } else {
                free(vis_rgb);
                vis_rgb = fresh_rgb;
                vis_w = fw;
                vis_h = fh;
            }
        }
    }
    if (!vis_rgb || vis_w <= 0 || vis_h <= 0) {
        free(vis_rgb);
        return false;
    }

    char app_id_buf[64] = "";
    agent_last_app_id(la, app_id_buf, sizeof(app_id_buf));
    const char *app_id = app_id_buf[0] ? app_id_buf : "desktop";

    /* Milestone 25: Persistent Self-Learning Icon Atlas fast-path (<1ms, 0 VLM calls, dHash-guarded!). */
    {
        float atlas_sc = 0.0f;
        int32_t ax = -1, ay = -1;
        pthread_mutex_lock(&la->toolbelt_mu);
        ensure_toolbelt_init_locked(la);
        bool atlas_hit = rosie_cu_atlas_find_by_query(&la->toolbelt.icon_atlas, app_id, visual_query,
                                                      vis_rgb, vis_w, vis_h, &ax, &ay, &atlas_sc);
        pthread_mutex_unlock(&la->toolbelt_mu);
        if (atlas_hit) {
            *x_out = ax;
            *y_out = ay;
            if (agent_debug_logs_enabled()) {
                char red_q[80] = "";
                agent_redact_snippet(visual_query, red_q, sizeof(red_q));
                fprintf(stderr, "rosie-agent: visual_ground(\"%.60s\") [icon-atlas %s sc=%.2f] -> ok=1 pos=(%d,%d) (<1ms)\n",
                        red_q, app_id, atlas_sc, ax, ay);
            } else {
                fprintf(stderr, "rosie-agent: visual_ground(len=%zu) [icon-atlas %s sc=%.2f] -> ok=1 pos=(%d,%d)\n",
                        strlen(visual_query), app_id, atlas_sc, ax, ay);
            }
            fflush(stderr);
            free(vis_rgb);
            return true;
        }
    }

    VoxConfig cfg_copy;
    agent_clone_config(la, &cfg_copy);
    bool use_ocr  = cfg_copy.agent_ocr_enabled;
    bool use_spec = cfg_copy.agent_vision_specialist;
    bool has_spec = (use_spec && la->specialist && rosie_vision_specialist_available(la->specialist));
    bool allow_4b_fastpath = (!has_spec) || cfg_copy.agent_vision_ocr_fastpath;
    RosieGroundResult gr = {0};

    const RosieCuVisionBackend *vbe = allow_4b_fastpath ? rosie_cu_gemma_vision_backend() : NULL;
    if (vbe && vbe->ask_vision) {
        RosieSceneGraph ground_scene;
        agent_copy_last_scene(la, &ground_scene);
        uint32_t ocr_n = 0u;
        if (use_ocr) {
            pthread_mutex_lock(&la->ocr_mu);
            ensure_ocr_init_locked(la);
            if (la->ocr && la->ocr_be && la->ocr_be->extract_roi) {
                RosieCuRect full_roi = { 0, 0, vis_w, vis_h };
                ocr_n = la->ocr_be->extract_roi(la->ocr, vis_rgb, vis_w, vis_h,
                                                vis_w * 3, full_roi, &ground_scene);
            }
            pthread_mutex_unlock(&la->ocr_mu);
        }

        RosieCuVisionBackend gemma_single = *vbe;
        gemma_single.ask_vision_pair = NULL;

        bool try_ocr_fast = !has_spec || rosie_cu_ground_should_try_ocr_fastpath(&ground_scene, visual_query);
        if (try_ocr_fast) {
            gr = rosie_cu_ground_run(
                &gemma_single, &cfg_copy, vis_rgb, vis_w, vis_h, &ground_scene, visual_query
            );
            fprintf(stderr, "rosie-agent: visual_ground(len=%zu) [gemma4+ocr=%u fast=%d %dx%d] -> ok=%d abs=%d pos=(%.0f,%.0f) mode=%s calls=%u\n",
                    strlen(visual_query), ocr_n, try_ocr_fast ? 1 : 0, vis_w, vis_h, gr.ok ? 1 : 0, gr.target_absent ? 1 : 0,
                    gr.px, gr.py, rosie_cu_ground_mode_name(gr.mode), gr.vision_calls);
            fflush(stderr);
            if (gr.ok && !gr.target_absent &&
                (gr.mode == ROSIE_GROUND_MODE_OCR_SOM || !has_spec)) {
                *x_out = (int32_t)(gr.px + 0.5f);
                *y_out = (int32_t)(gr.py + 0.5f);
                vox_config_clear(&cfg_copy);
                free(vis_rgb);
                return true;
            }
        }
    }

    if (has_spec) {
        if (use_ocr && !rosie_vision_specialist_is_loaded(la->specialist) &&
            !rosie_cu_ground_instruction_needs_vision(visual_query)) {
            RosieCuTextAnchor anchors[4];
            size_t na = lx_find_text_anchors(la, vis_rgb, vis_w, vis_h, visual_query, anchors, 4u);
            if (na == 1u && anchors[0].score >= 8.5f) {
                int32_t ax = (int32_t)(anchors[0].cx + 0.5f);
                int32_t ay = (int32_t)(anchors[0].cy + 0.5f);
                if (ax >= 0 && ay >= 0) {
                    *x_out = ax;
                    *y_out = ay;
                    fprintf(stderr, "rosie-agent: visual_ground(len=%zu) [unique-ocr sc=%.1f %dx%d] -> ok=1 pos=(%d,%d) (0 VRAM)\n",
                            strlen(visual_query), (double)anchors[0].score, vis_w, vis_h, ax, ay);
                    fflush(stderr);
                    vox_config_clear(&cfg_copy);
                    free(vis_rgb);
                    return true;
                }
            }
        }

        /* Milestone 84: Pluggable Cloud/Remote Vision Grounder when ROSIE_MROLE_VISION is bound! */
        pthread_mutex_lock(&la->infer_mu);
        (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
        bool remote_vis = rosie_infer_role_uses_remote(&la->infer, ROSIE_MROLE_VISION);
        pthread_mutex_unlock(&la->infer_mu);
        if (remote_vis) {
            RosieInferImage im = { .rgb = vis_rgb, .width = vis_w, .height = vis_h };
            char gprompt[512];
            snprintf(gprompt, sizeof(gprompt),
                     "Locate the UI element: \"%s\". Reply ONLY with JSON {\"x\": <number>, \"y\": <number>} "
                     "marking the center of the element in 0..1000 normalized coordinates.",
                     visual_query);
            RosieInferRequest ireq;
            memset(&ireq, 0, sizeof(ireq));
            ireq.system_prompt      = "You are a precise UI coordinate grounder. Reply strictly with JSON {\"x\":N,\"y\":N}.";
            ireq.user_prompt        = gprompt;
            ireq.image              = &im;
            ireq.default_temp       = 0.0f;
            ireq.default_max_tokens = 64;
            ireq.stream             = false;
            ireq.want_json          = true;
            ireq.incognito          = rosie_linux_agent_is_incognito(la);
            ireq.auto_hush          = agent_privacy_is_hushed_or_incognito(la);

            RosieInferResult ires;
            rosie_infer_result_init(&ires);
            pthread_mutex_lock(&la->infer_mu);
            bool gok = rosie_infer_run_role(&la->infer, ROSIE_MROLE_VISION, &ireq, &ires);
            pthread_mutex_unlock(&la->infer_mu);
            if (gok && ires.text.data) {
                const char *obj = rosie_json_find_llm_object(ires.text.data);
                int64_t rx = -1, ry = -1;
                if (obj && rosie_json_get_int(obj, "x", &rx) && rosie_json_get_int(obj, "y", &ry) &&
                    rx >= 0 && ry >= 0) {
                    int nx = 0, ny = 0;
                    rosie_infer_to_norm1000(ires.coord_space, (double)rx, (double)ry,
                                            ires.sent_img_w > 0 ? ires.sent_img_w : vis_w,
                                            ires.sent_img_h > 0 ? ires.sent_img_h : vis_h,
                                            &nx, &ny);
                    *x_out = (int32_t)(((int64_t)nx * vis_w) / 1000);
                    *y_out = (int32_t)(((int64_t)ny * vis_h) / 1000);
                    fprintf(stderr, "rosie-agent: visual_ground [remote:%s/%s] -> ok=1 pos=(%d,%d) ttft=%lldms\n",
                            ires.used_provider_id, ires.used_wire_model, *x_out, *y_out,
                            (long long)ires.ttft_ms);
                    fflush(stderr);
                    rosie_infer_result_clear(&ires);
                    vox_config_clear(&cfg_copy);
                    free(vis_rgb);
                    return true;
                }
            }
            rosie_infer_result_clear(&ires);
        }

        char smode[32] = "";
        RosieGroundResult sres;
        memset(&sres, 0, sizeof(sres));
        pthread_mutex_lock(&la->vram_slot_mu);
        if (!rosie_vision_specialist_is_loaded(la->specialist)) {
            RosieHwInfo hw = {0};
            rosie_hw_probe(&hw);
            uint64_t spec_need = rosie_vision_specialist_est_vram_mb(la->specialist);
            if (spec_need < 6400u) spec_need = 6400u;
            uint64_t reserve = (cfg_copy.llm_vram_reserve_mb >= 256)
                ? (uint64_t)cfg_copy.llm_vram_reserve_mb : 1024u;
            if (la->brain && rosie_vision_specialist_is_loaded(la->brain) &&
                rosie_hw_vram_should_evict_peer(hw.vram_free_mb, spec_need, reserve)) {
                fprintf(stderr, "rosie-agent: cooperative VRAM swap (%llu MiB free < %llu+%llu MiB) — unloading brain slot (%s) for Vision Specialist\n",
                        (unsigned long long)hw.vram_free_mb, (unsigned long long)spec_need,
                        (unsigned long long)reserve, rosie_vision_specialist_model_name(la->brain));
                fflush(stderr);
                rosie_vision_specialist_unload(la->brain);
                rosie_sleep_ms(140);
                rosie_hw_probe(&hw);
            }
            if (hw.vram_free_mb > 0u && hw.vram_free_mb < (spec_need + reserve)) {
                fprintf(stderr, "rosie-agent: VRAM tight (%llu MiB free < %llu MiB) — releasing GPU TTS worker before loading Vision Specialist\n",
                        (unsigned long long)hw.vram_free_mb, (unsigned long long)(spec_need + reserve));
                fflush(stderr);
                rosie_tts_release_gpu_memory(&cfg_copy);
                rosie_sleep_ms(180);
            }
        }
        bool spec_ok = rosie_vision_specialist_ground_ex(la->specialist, vis_rgb, vis_w, vis_h,
                                                         visual_query, x_out, y_out, smode, sizeof(smode), &sres);
        pthread_mutex_unlock(&la->vram_slot_mu);

        if (spec_ok) {
            bool hover_verify = cfg_copy.agent_vision_hover_verify && cfg_copy.agent_ocr_enabled;

            if (hover_verify && sres.low_confidence && sres.n_alts > 0u) {
                RosieHoverProbeResult h0 = {0};
                float best_sc = 0.0f;
                int32_t best_x = *x_out, best_y = *y_out;
                if (lx_hover_probe(la, app_id, *x_out, *y_out, &h0) && h0.found && h0.tooltip[0]) {
                    best_sc = rosie_cu_ground_score_tooltip(visual_query, h0.tooltip);
                }
                if (best_sc < 0.45f) {
                    size_t try_n = (sres.n_alts > 2u) ? 2u : sres.n_alts;
                    for (size_t k = 0; k < try_n; k++) {
                        int32_t ax = (int32_t)(sres.alt_px[k] + 0.5f);
                        int32_t ay = (int32_t)(sres.alt_py[k] + 0.5f);
                        RosieHoverProbeResult hk = {0};
                        if (lx_hover_probe(la, app_id, ax, ay, &hk) && hk.found && hk.tooltip[0]) {
                            float sc = rosie_cu_ground_score_tooltip(visual_query, hk.tooltip);
                            if (sc >= 0.45f && sc > best_sc + 0.15f) {
                                best_sc = sc;
                                best_x  = ax;
                                best_y  = ay;
                                rosie_strlcpy(smode, "v8-hover-verified", sizeof(smode));
                            }
                        }
                    }
                    *x_out = best_x;
                    *y_out = best_y;
                }
            }

            pthread_mutex_lock(&la->perception_mu);
            la->last_ground_res = sres;
            la->has_last_ground = true;
            pthread_mutex_unlock(&la->perception_mu);
            fprintf(stderr, "rosie-agent: visual_ground(len=%zu) [specialist %dx%d] -> ok=1 pos=(%d,%d) mode=%s low_conf=%d alts=%zu\n",
                    strlen(visual_query), vis_w, vis_h, *x_out, *y_out, smode,
                    sres.low_confidence ? 1 : 0, sres.n_alts);
            fflush(stderr);
            vox_config_clear(&cfg_copy);
            free(vis_rgb);
            return true;
        }
    }

    vox_config_clear(&cfg_copy);
    free(vis_rgb);

    if (gr.ok && !gr.target_absent) {
        *x_out = (int32_t)(gr.px + 0.5f);
        *y_out = (int32_t)(gr.py + 0.5f);
        return true;
    }
    return false;
}

/* Milestone 25: Live post-click visual effect check (<5ms diff). If a low-confidence visual click
 * mutated <0.5% of BOTH the local 144x144 patch and the screen, propose the top runner-up candidate! */
static bool lx_verify_visual_click(void *ctx, int32_t x, int32_t y,
                                   int32_t *retry_x_out, int32_t *retry_y_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (retry_x_out) *retry_x_out = -1;
    if (retry_y_out) *retry_y_out = -1;
    if (!la) return true;
    pthread_mutex_lock(&la->cfg_mu);
    bool enabled = la->cfg.agent_vision_click_verify;
    pthread_mutex_unlock(&la->cfg_mu);
    if (!enabled) return true;

    uint8_t *before_rgb = NULL;
    int32_t bw = 0, bh = 0;
    if (!agent_copy_last_rgb(la, &before_rgb, &bw, &bh, NULL, NULL) || !before_rgb) return true;

    rosie_sleep_ms(140u);
    uint8_t *after_rgb = NULL;
    int32_t aw = 0, ah = 0;
    if (!capture_rgb_via_grim(&after_rgb, &aw, &ah) || !after_rgb || aw != bw || ah != bh) {
        free(after_rgb);
        free(before_rgb);
        return true;
    }
    float local_diff = 0.0f, global_diff = 0.0f;
    bool local_chg  = rosie_cu_rgb_patch_changed(before_rgb, after_rgb, aw, ah, x, y, 72, &local_diff);
    bool global_chg = rosie_cu_rgb_patch_changed(before_rgb, after_rgb, aw, ah, aw / 2, ah / 2, aw / 2, &global_diff);
    free(after_rgb);
    free(before_rgb);
    if (local_chg || global_chg) return true;

    pthread_mutex_lock(&la->perception_mu);
    bool has_alt = (la->has_last_ground && la->last_ground_res.low_confidence && la->last_ground_res.n_alts > 0u);
    int32_t rx = has_alt ? (int32_t)(la->last_ground_res.alt_px[0] + 0.5f) : -1;
    int32_t ry = has_alt ? (int32_t)(la->last_ground_res.alt_py[0] + 0.5f) : -1;
    pthread_mutex_unlock(&la->perception_mu);

    if (has_alt) {
        if (retry_x_out) *retry_x_out = rx;
        if (retry_y_out) *retry_y_out = ry;
        fprintf(stderr, "rosie-agent: post-click no-op at (%d,%d) (diff=%.4f/%.4f) -> retrying runner-up (%d,%d)\n",
                x, y, local_diff, global_diff, rx, ry);
        fflush(stderr);
        return false;
    }
    return true;
}

static gboolean schedule_brain_idle_main(gpointer data);

/* Cooperative VRAM Slot Coordinator for the Dynamic Brain Slot:
 * Before spawning the Brain worker, unload the Vision Specialist (and GPU TTS if still tight)
 * whenever free VRAM cannot hold both models simultaneously with full GPU layers. */
static void lx_prepare_vram_for_brain(RosieLinuxAgent *la, const VoxConfig *cfg) {
    if (!la || !la->brain || !rosie_vision_specialist_available(la->brain)) return;
    if (rosie_vision_specialist_is_loaded(la->brain)) return;

    RosieHwInfo hw = {0};
    rosie_hw_probe(&hw);
    uint64_t brain_need = rosie_vision_specialist_est_vram_mb(la->brain);
    if (brain_need < 5120u) brain_need = 5120u;
    uint64_t reserve = (cfg && cfg->llm_vram_reserve_mb >= 256)
        ? (uint64_t)cfg->llm_vram_reserve_mb : 1024u;

    if (la->specialist && rosie_vision_specialist_is_loaded(la->specialist) &&
        rosie_hw_vram_should_evict_peer(hw.vram_free_mb, brain_need, reserve)) {
        fprintf(stderr, "rosie-agent: cooperative VRAM swap (%llu MiB free < %llu+%llu MiB) — unloading Vision Specialist for brain slot (%s)\n",
                (unsigned long long)hw.vram_free_mb, (unsigned long long)brain_need,
                (unsigned long long)reserve, rosie_vision_specialist_model_name(la->brain));
        fflush(stderr);
        rosie_vision_specialist_unload(la->specialist);
        rosie_sleep_ms(140);
        rosie_hw_probe(&hw);
    }
    if (cfg && hw.vram_free_mb > 0u && hw.vram_free_mb < (brain_need + reserve)) {
        rosie_tts_release_gpu_memory(cfg);
        rosie_sleep_ms(140);
    }
}

static void agent_post_brain_idle_schedule(RosieLinuxAgent *la) {
    if (!la || atomic_load(&la->shutting_down)) return;
    pthread_mutex_lock(&la->ui_mu);
    if (!atomic_load(&la->shutting_down) && la->brain_sched_idle_id == 0u) {
        la->brain_sched_idle_id = g_idle_add_full(G_PRIORITY_DEFAULT, schedule_brain_idle_main, la, NULL);
    }
    pthread_mutex_unlock(&la->ui_mu);
}

static gboolean spec_idle_ctrl_main(gpointer data);

static void agent_post_specialist_idle_ctrl(RosieLinuxAgent *la, bool arm) {
    if (!la || atomic_load(&la->shutting_down)) return;
    pthread_mutex_lock(&la->ui_mu);
    la->spec_sched_arm = arm;
    if (!atomic_load(&la->shutting_down) && la->spec_sched_idle_id == 0u) {
        la->spec_sched_idle_id = g_idle_add_full(G_PRIORITY_DEFAULT, spec_idle_ctrl_main, la, NULL);
    }
    pthread_mutex_unlock(&la->ui_mu);
}

/* Unified Multimodal Vision helper (DRY):
 * Handles optional bilinear downscaling, cooperative VRAM eviction under `vram_slot_mu`,
 * Dynamic Brain Vision (`Qwen3.5-9B`) -> idle unload timer, and resident Gemma 4 Vision fallback. */
static bool lx_ask_multimodal_vision(RosieLinuxAgent *la, const VoxConfig *cfg_copy,
                                     const uint8_t *rgb, int32_t W, int32_t H,
                                     int32_t target_w, int32_t target_h, int32_t max_edge,
                                     const char *sys_prompt, const char *user_prompt,
                                     float temp, int max_tok,
                                     char *out, size_t out_cap, double *tot_ms_out) {
    if (!la || !cfg_copy || !rgb || W <= 0 || H <= 0 || !sys_prompt || !user_prompt ||
        !out || out_cap == 0u) {
        return false;
    }
    out[0] = '\0';
    if (tot_ms_out) *tot_ms_out = 0.0;

    int32_t dw = (target_w > 0) ? target_w : W;
    int32_t dh = (target_h > 0) ? target_h : H;
    if (target_w <= 0 && target_h <= 0 && max_edge > 0 && (dw > max_edge || dh > max_edge)) {
        if (dw >= dh) { dh = (int32_t)((int64_t)dh * max_edge / dw); dw = max_edge; }
        else          { dw = (int32_t)((int64_t)dw * max_edge / dh); dh = max_edge; }
        if (dw < 32) dw = 32;
        if (dh < 32) dh = 32;
    }

    uint8_t *resized = NULL;
    const uint8_t *use_rgb = rgb;
    if (dw != W || dh != H) {
        resized = (uint8_t *)malloc((size_t)dw * (size_t)dh * 3u);
        if (!resized || !rosie_cu_rgb_resize_bilinear(rgb, W, H, resized, dw, dh)) {
            free(resized);
            return false;
        }
        use_rgb = resized;
    }

    int64_t t0 = rosie_time_monotonic_us();
    bool ok = false;

    /* Milestone 84: Pluggable Vision Role (Cerebras/Groq/xAI/OpenRouter/Gemini/Anthropic/Custom) */
    pthread_mutex_lock(&la->infer_mu);
    (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
    bool remote_vis_ask = rosie_infer_role_uses_remote(&la->infer, ROSIE_MROLE_VISION);
    pthread_mutex_unlock(&la->infer_mu);
    if (remote_vis_ask) {
        RosieInferImage im = { .rgb = use_rgb, .width = dw, .height = dh };
        RosieInferRequest ireq;
        memset(&ireq, 0, sizeof(ireq));
        ireq.system_prompt      = sys_prompt;
        ireq.user_prompt        = user_prompt;
        ireq.image              = &im;
        ireq.default_temp       = temp;
        ireq.default_max_tokens = max_tok;
        ireq.stream             = false;
        ireq.incognito          = rosie_linux_agent_is_incognito(la);
        ireq.auto_hush          = agent_privacy_is_hushed_or_incognito(la);

        RosieInferResult ires;
        rosie_infer_result_init(&ires);
        pthread_mutex_lock(&la->infer_mu);
        bool rok = rosie_infer_run_role(&la->infer, ROSIE_MROLE_VISION, &ireq, &ires);
        pthread_mutex_unlock(&la->infer_mu);
        if (rok && ires.text.data && ires.text.data[0]) {
            rosie_strlcpy(out, ires.text.data, out_cap);
            if (tot_ms_out) *tot_ms_out = (double)(rosie_time_monotonic_us() - t0) / 1000.0;
            ok = true;
            fprintf(stderr, "rosie-agent: vision_ask [remote:%s/%s] -> %zuB (%lldms)\n",
                    ires.used_provider_id, ires.used_wire_model, ires.text.len, (long long)ires.total_ms);
            fflush(stderr);
        }
        rosie_infer_result_clear(&ires);
    }

    if (!ok && la->brain && rosie_vision_specialist_has_vision(la->brain)) {
        pthread_mutex_lock(&la->vram_slot_mu);
        lx_prepare_vram_for_brain(la, cfg_copy);
        ok = rosie_vision_specialist_ask_vision(la->brain, use_rgb, dw, dh, sys_prompt,
                                                user_prompt, temp, max_tok, false, out, out_cap);
        pthread_mutex_unlock(&la->vram_slot_mu);
        if (ok && out[0]) {
            if (tot_ms_out) *tot_ms_out = (double)(rosie_time_monotonic_us() - t0) / 1000.0;
            agent_post_brain_idle_schedule(la);
        } else {
            ok = false;
        }
    }
#ifdef ROSIE_HAS_MTMD
    if (!ok) {
        RosieScreenImage simg = { .rgb = (uint8_t *)(uintptr_t)use_rgb, .width = dw, .height = dh };
        double enc_ms = 0.0, g_tot_ms = 0.0;
        char *resp = rosie_gemma_generate_vision(cfg_copy, sys_prompt, user_prompt,
                                                 &simg, temp, max_tok, &enc_ms, &g_tot_ms);
        if (resp && *resp) {
            rosie_strlcpy(out, resp, out_cap);
            if (tot_ms_out) *tot_ms_out = g_tot_ms;
            ok = true;
        }
        free(resp);
    }
#endif
    free(resized);
    return ok && out[0] != '\0';
}

typedef struct {
    RosieStr            accum;
    RosieVisionStreamCb on_partial;
    void               *ud;
} AgentInferStreamBridge;

static void agent_infer_on_text(const char *delta, void *ud) {
    AgentInferStreamBridge *sb = (AgentInferStreamBridge *)ud;
    if (!sb || !delta || !*delta) return;
    rosie_str_append(&sb->accum, delta);
    if (sb->on_partial && sb->accum.data) {
        sb->on_partial(sb->accum.data, sb->ud);
    }
}

/* Unified explicit-mode LLM dispatcher (never guesses vision attachment via prompt substrings!). */
static bool lx_llm_dispatch_role(RosieLinuxAgent *la, RosieModelRole role,
                                 const char *sys_prompt, const char *user_prompt,
                                 bool attach_screen, bool is_chat, bool use_chat_think,
                                 float temp, int max_tok,
                                 RosieVisionStreamCb on_partial, void *stream_ud,
                                 char *raw_out, size_t raw_cap) {
    if (!la || !sys_prompt || !user_prompt || !raw_out || raw_cap == 0u) return false;
    raw_out[0] = '\0';

    VoxConfig cfg_copy;
    agent_clone_config(la, &cfg_copy);
    RosieRemoteClient *rcli = agent_ref_remote(la);
    if (use_chat_think) cfg_copy.llm_disable_thinking = false;

    /* Milestone 16: Transparent VWP1 GPU offloading when thin-client Remote mode is connected! */
    if (rcli) {
        bool r_ok = false;
        if (rosie_remote_get_caps(rcli) & VWP_CAP_LLM) {
            r_ok = rosie_remote_llm_request(rcli, sys_prompt, user_prompt, NULL, 0u,
                                            (uint16_t)max_tok, raw_out, raw_cap, 30000);
        }
        rosie_remote_unref(rcli);
        rcli = NULL;
        if (r_ok) {
            if (agent_debug_logs_enabled()) {
                char red[220] = "";
                agent_redact_snippet(raw_out, red, sizeof(red));
                fprintf(stderr, "rosie-agent: decide [remote VWP1] -> %.200s\n", red);
            } else {
                fprintf(stderr, "rosie-agent: decide [remote VWP1] -> %zuB\n", strlen(raw_out));
            }
            fflush(stderr);
            vox_config_clear(&cfg_copy);
            return true;
        }
    }

    if (attach_screen) {
        uint8_t *scr_rgb = NULL;
        int32_t sw = 0, sh = 0;
        bool is_veiled = false;
        bool has_scr = agent_copy_last_rgb(la, &scr_rgb, &sw, &sh, NULL, &is_veiled);
        if (!has_scr || !is_veiled) {
            uint8_t *vrgb = NULL;
            int32_t vw0 = 0, vh0 = 0;
            if (capture_rgb_veiled(la, &vrgb, &vw0, &vh0) && vrgb && vw0 > 0 && vh0 > 0) {
                size_t bytes = (size_t)vw0 * (size_t)vh0 * 3u;
                uint8_t *dup = (uint8_t *)malloc(bytes);
                if (dup) {
                    memcpy(dup, vrgb, bytes);
                    agent_swap_last_rgb(la, vrgb, vw0, vh0, true, false);
                    free(scr_rgb);
                    scr_rgb = dup;
                    sw = vw0;
                    sh = vh0;
                } else {
                    free(scr_rgb);
                    scr_rgb = vrgb;
                    sw = vw0;
                    sh = vh0;
                }
            }
        }
        if (scr_rgb && sw > 0 && sh > 0) {
            pthread_mutex_lock(&la->perception_mu);
            uint32_t cur_nodes = la->last_scene.n_nodes;
            pthread_mutex_unlock(&la->perception_mu);
            bool sparse_ui = (cur_nodes < 3u ||
                              strstr(user_prompt, "A11Y_ELEMENTS: (none") != NULL);
            int32_t vw = 0, vh = 0;
            rosie_cu_planner_frame_dims(sw, sh, sparse_ui, &vw, &vh);
            bool vok = lx_ask_multimodal_vision(la, &cfg_copy, scr_rgb, sw, sh,
                                                vw, vh, 0, sys_prompt, user_prompt, temp, max_tok,
                                                raw_out, raw_cap, NULL);
            free(scr_rgb);
            if (vok) {
                const char *bname = (la->brain && rosie_vision_specialist_is_loaded(la->brain))
                                  ? rosie_vision_specialist_model_name(la->brain) : "resident";
                if (agent_debug_logs_enabled()) {
                    char red[220] = "";
                    agent_redact_snippet(raw_out, red, sizeof(red));
                    fprintf(stderr, "rosie-agent: decide [%s] -> %.200s\n", bname, red);
                } else {
                    fprintf(stderr, "rosie-agent: decide [%s] -> %zuB\n", bname, strlen(raw_out));
                }
                fflush(stderr);
                vox_config_clear(&cfg_copy);
                return true;
            }
        } else {
            free(scr_rgb);
        }
    }

    /* Text-only path: Milestone 84 Pluggable Router (Cerebras/Groq/xAI/OpenRouter/Anthropic/Gemini)
     * -> Local Dynamic Brain slot -> resident Gemma 4 E4B -> fallback LLM backend */
    pthread_mutex_lock(&la->infer_mu);
    (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
    bool use_remote_role = rosie_infer_role_uses_remote(&la->infer, role);
    pthread_mutex_unlock(&la->infer_mu);

    if (use_remote_role) {
        AgentInferStreamBridge sbridge;
        rosie_str_init(&sbridge.accum, 256u);
        sbridge.on_partial = on_partial;
        sbridge.ud         = stream_ud;

        RosieInferRequest ireq;
        memset(&ireq, 0, sizeof(ireq));
        ireq.system_prompt      = sys_prompt;
        ireq.user_prompt        = user_prompt;
        ireq.default_temp       = temp;
        ireq.default_max_tokens = max_tok;
        ireq.stream             = (on_partial != NULL);
        ireq.want_json          = (role == ROSIE_MROLE_AGENT);
        ireq.incognito          = rosie_linux_agent_is_incognito(la);
        ireq.auto_hush          = agent_privacy_is_hushed_or_incognito(la);
        ireq.has_vault_data     = (strstr(user_prompt, "RETRIEVED_VAULT_NOTES") != NULL);
        ireq.cancel             = &la->shutting_down;
        ireq.on_text            = on_partial ? agent_infer_on_text : NULL;
        ireq.cb_ud              = &sbridge;

        RosieInferResult ires;
        rosie_infer_result_init(&ires);
        pthread_mutex_lock(&la->infer_mu);
        bool rok = rosie_infer_run_role(&la->infer, role, &ireq, &ires);
        pthread_mutex_unlock(&la->infer_mu);
        rosie_str_clear(&sbridge.accum);

        if (rok && ires.text.data && ires.text.data[0]) {
            rosie_strlcpy(raw_out, ires.text.data, raw_cap);
            fprintf(stderr, "rosie-agent: decide [remote:%s/%s%s] -> %zuB (ttft=%lldms, tot=%lldms)\n",
                    ires.used_provider_id, ires.used_wire_model,
                    ires.used_fallback ? " fallback" : "",
                    ires.text.len, (long long)ires.ttft_ms, (long long)ires.total_ms);
            fflush(stderr);
            rosie_infer_result_clear(&ires);
            vox_config_clear(&cfg_copy);
            return true;
        }
        if (ires.blocked_by_privacy) {
            fprintf(stderr, "rosie-agent: privacy gate blocked cloud role=%s — failing over to local model\n",
                    rosie_model_role_name(role));
        } else if (ires.error[0]) {
            fprintf(stderr, "rosie-agent: remote role=%s failed (%s) — failing over to local model\n",
                    rosie_model_role_name(role), ires.error);
        }
        fflush(stderr);
        rosie_infer_result_clear(&ires);
    }

    if (la->brain && rosie_vision_specialist_available(la->brain)) {
        pthread_mutex_lock(&la->vram_slot_mu);
        lx_prepare_vram_for_brain(la, &cfg_copy);
        bool got_brain = rosie_vision_specialist_ask_text_stream(
            la->brain, sys_prompt, user_prompt,
            temp, max_tok, false, on_partial, stream_ud, raw_out, raw_cap);
        pthread_mutex_unlock(&la->vram_slot_mu);
        if (got_brain && raw_out[0]) {
            agent_post_brain_idle_schedule(la);
            if (agent_debug_logs_enabled()) {
                char red[220] = "";
                agent_redact_snippet(raw_out, red, sizeof(red));
                fprintf(stderr, "rosie-agent: decide [%s] -> %.200s\n",
                        rosie_vision_specialist_model_name(la->brain), red);
            } else {
                fprintf(stderr, "rosie-agent: decide [%s] -> %zuB\n",
                        rosie_vision_specialist_model_name(la->brain), strlen(raw_out));
            }
            fflush(stderr);
            vox_config_clear(&cfg_copy);
            return true;
        }
    }

    char *resp = NULL;
#ifdef ROSIE_HAS_MTMD
    resp = rosie_gemma_generate_text(&cfg_copy, sys_prompt, user_prompt,
                                     temp, max_tok, on_partial, stream_ud);
#else
    const VoxLlmBackend *llm = vox_llm_backend();
    if (llm && llm->transform) {
        resp = llm->transform(&cfg_copy, user_prompt, sys_prompt, is_chat ? "chat" : "agent", NULL, NULL);
    }
#endif
    (void)is_chat;
    vox_config_clear(&cfg_copy);
    if (!resp) return false;
    rosie_strlcpy(raw_out, resp, raw_cap);
    if (agent_debug_logs_enabled()) {
        char red[220] = "";
        agent_redact_snippet(resp, red, sizeof(red));
        fprintf(stderr, "rosie-agent: decide [resident] -> %.200s\n", red);
    } else {
        fprintf(stderr, "rosie-agent: decide [resident] -> %zuB\n", strlen(resp));
    }
    fflush(stderr);
    free(resp);
    return true;
}

static bool lx_llm_dispatch(RosieLinuxAgent *la, const char *sys_prompt, const char *user_prompt,
                            bool attach_screen, bool is_chat, bool use_chat_think,
                            float temp, int max_tok,
                            RosieVisionStreamCb on_partial, void *stream_ud,
                            char *raw_out, size_t raw_cap) {
    return lx_llm_dispatch_role(la, is_chat ? ROSIE_MROLE_CHAT : ROSIE_MROLE_AGENT,
                                sys_prompt, user_prompt, attach_screen, is_chat, use_chat_think,
                                temp, max_tok, on_partial, stream_ud, raw_out, raw_cap);
}

/* Explicit zero-vision text call for background workflows, DOM healing, and browser diagnosis. */
static bool lx_ask_text_only(RosieLinuxAgent *la, const char *sys_prompt, const char *user_prompt,
                             int max_tok, char *raw_out, size_t raw_cap) {
    return lx_llm_dispatch(la, sys_prompt, user_prompt, false, false, false,
                           0.0f, max_tok > 0 ? max_tok : 320, NULL, NULL, raw_out, raw_cap);
}

bool rosie_linux_agent_think_text(RosieLinuxAgent *la, const char *sys_prompt,
                                  const char *user_prompt, int max_tokens,
                                  char *out, size_t out_cap) {
    if (!la || !sys_prompt || !user_prompt || !out || out_cap == 0u) return false;
    return lx_llm_dispatch_role(la, ROSIE_MROLE_MEETING, sys_prompt, user_prompt, false, false, false,
                                0.15f, max_tokens > 0 ? max_tokens : 768, NULL, NULL, out, out_cap);
}

void rosie_linux_agent_set_meeting_host(RosieLinuxAgent *la,
                                        RosieLinuxMeetingActiveFn is_active_fn,
                                        RosieLinuxMeetingHostCb   action_cb,
                                        void                     *userdata) {
    if (!la) return;
    pthread_mutex_lock(&la->cfg_mu);
    la->meeting_active_fn = is_active_fn;
    la->meeting_action_cb = action_cb;
    la->meeting_host_ud   = userdata;
    pthread_mutex_unlock(&la->cfg_mu);
}

void rosie_linux_agent_set_meeting_companion_cb(RosieLinuxAgent            *la,
                                                RosieLinuxMeetingSnapJsonCb snap_cb,
                                                RosieLinuxMeetingCompOpCb   op_cb,
                                                void                       *userdata) {
    if (!la) return;
    pthread_mutex_lock(&la->cfg_mu);
    la->meeting_snap_cb    = snap_cb;
    la->meeting_comp_op_cb = op_cb;
    la->meeting_comp_ud    = userdata;
    pthread_mutex_unlock(&la->cfg_mu);
}

static bool lx_decide_next_stream(void *ctx, const char *sys_prompt, const char *user_prompt,
                                  RosieVisionStreamCb on_partial, void *stream_ud,
                                  char *raw_out, size_t raw_cap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !sys_prompt || !user_prompt || !raw_out || raw_cap == 0u) return false;

    pthread_mutex_lock(&la->cfg_mu);
    bool chat_think_cfg = la->cfg.llm_chat_thinking;
    pthread_mutex_unlock(&la->cfg_mu);

    bool is_planner      = (strstr(sys_prompt, "task planner") != NULL ||
                            strstr(sys_prompt, "mission splitter") != NULL ||
                            strstr(sys_prompt, "live task controller") != NULL);
    bool is_skill_author = (strstr(sys_prompt, "Rosie Skill Markdown") != NULL);
    bool is_chat         = (strstr(sys_prompt, "voice companion running on the user's computer") != NULL ||
                            strstr(sys_prompt, "continuous hands-free voice chat") != NULL);
    bool is_chat_grounded = (is_chat && (strstr(user_prompt, "VISUAL_CONTEXT (") != NULL ||
                                         strstr(user_prompt, "VAULT_SYNTHESIS_CONTEXT:") != NULL));
    bool use_chat_think  = (is_chat && !is_chat_grounded && chat_think_cfg);
    bool attach_screen   = (!is_planner && !is_skill_author && !is_chat);
    float temp           = (is_chat && !is_chat_grounded) ? 0.35f : 0.0f;
    int  max_tok         = is_skill_author ? 900 : (use_chat_think ? 720 : (is_chat ? 520 : 380));

    return lx_llm_dispatch(la, sys_prompt, user_prompt, attach_screen, is_chat, use_chat_think,
                           temp, max_tok, on_partial, stream_ud, raw_out, raw_cap);
}

static bool lx_decide_next(void *ctx, const char *sys_prompt, const char *user_prompt,
                           char *raw_out, size_t raw_cap) {
    return lx_decide_next_stream(ctx, sys_prompt, user_prompt, NULL, NULL, raw_out, raw_cap);
}

static bool lx_bridge_available(void *ctx) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !la->bridge || !atomic_load(&la->bridge_matches_active) ||
        !rosie_cu_bridge_connected(la->bridge)) {
        return false;
    }
    char app_id[64] = "";
    agent_last_app_id(la, app_id, sizeof(app_id));
    return !rosie_cu_app_is_terminal(app_id);
}

static bool lx_bridge_click(void *ctx, uint32_t bridge_elem_id, const char *label_hint) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    return la && la->bridge && rosie_cu_bridge_click(la->bridge, bridge_elem_id, label_hint, 800);
}

static bool lx_bridge_type(void *ctx, uint32_t bridge_elem_id, const char *text, bool submit) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    return la && la->bridge && rosie_cu_bridge_type(la->bridge, bridge_elem_id, text, submit, 1000);
}

static bool lx_bridge_scroll(void *ctx, int32_t dy) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    return la && la->bridge && rosie_cu_bridge_scroll(la->bridge, dy, 600);
}

static bool app_is_browser_window(const char *app_id) {
    if (!app_id || !*app_id) return false;
    char *low = rosie_utf8_tolower(app_id);
    if (!low) return false;
    bool b = (strstr(low, "firefox") != NULL || strstr(low, "chromium") != NULL ||
              strstr(low, "chrome") != NULL || strstr(low, "brave") != NULL ||
              strstr(low, "zen") != NULL || strstr(low, "vivaldi") != NULL ||
              strstr(low, "librewolf") != NULL || strstr(low, "edge") != NULL ||
              strstr(low, "opera") != NULL || strstr(low, "floorp") != NULL ||
              strstr(low, "waterfox") != NULL);
    free(low);
    return b;
}

static void lx_focus_connected_browser_if_needed(RosieLinuxAgent *la) {
    if (!la) return;
    char app_id[64] = "";
    agent_last_app_id(la, app_id, sizeof(app_id));
    if (atomic_load(&la->bridge_matches_active) && app_is_browser_window(app_id)) return;
    char bhost[64] = "";
    if (la->bridge && rosie_cu_bridge_active_host(la->bridge, bhost, sizeof(bhost)) && bhost[0]) {
        if (lx_focus_window(la, bhost)) return;
    }
    static const char *const k_browsers[] = {
        "firefox", "zen", "chromium", "google-chrome", "brave", "vivaldi",
        "librewolf", "microsoft-edge", "opera", "floorp", "waterfox"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_browsers); i++) {
        if (lx_focus_window(la, k_browsers[i])) return;
    }
}

static bool lx_bridge_navigate(void *ctx, const char *url) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    bool ok = la && la->bridge && atomic_load(&la->bridge_matches_active) &&
              rosie_cu_bridge_connected(la->bridge) &&
              rosie_cu_bridge_navigate(la->bridge, url, 1200);
    if (ok) {
        lx_yield_note_focus_jump(la, 700u);
        lx_focus_connected_browser_if_needed(la);
    }
    return ok;
}

static bool lx_bridge_switch_tab(void *ctx, const char *query) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    bool ok = la && la->bridge && rosie_cu_bridge_connected(la->bridge) &&
              rosie_cu_bridge_switch_tab(la->bridge, query, 1200);
    if (ok) {
        lx_yield_note_focus_jump(la, 900u);
        lx_focus_connected_browser_if_needed(la);
    }
    return ok;
}

static bool lx_bridge_new_tab(void *ctx, const char *url) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    bool ok = la && la->bridge && rosie_cu_bridge_connected(la->bridge) &&
              rosie_cu_bridge_new_tab(la->bridge, url, 1200);
    if (ok) {
        lx_yield_note_focus_jump(la, 900u);
        lx_focus_connected_browser_if_needed(la);
    }
    return ok;
}

static bool lx_bridge_close_tab(void *ctx, const char *query) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    return la && la->bridge && rosie_cu_bridge_connected(la->bridge) &&
           rosie_cu_bridge_close_tab(la->bridge, query, 1200);
}

static bool lx_bridge_read(void *ctx, char *out, size_t cap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !la->bridge || !out || cap == 0u) return false;
    out[0] = '\0';
    char hush_reason[64] = "";
    if (agent_active_window_is_sensitive(hush_reason, sizeof(hush_reason))) {
        fprintf(stderr, "rosie-privacy: auto-hush active (%s) — blocking bridge DOM read\n",
                hush_reason[0] ? hush_reason : "sensitive window");
        return false;
    }
    return rosie_cu_bridge_read_text(la->bridge, out, cap, 1000);
}

static bool lx_bridge_back(void *ctx) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    return la && la->bridge && rosie_cu_bridge_back(la->bridge, 1000);
}

static bool lx_bridge_wait_text(void *ctx, const char *needle, int timeout_ms) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    return la && la->bridge && rosie_cu_bridge_wait_text(la->bridge, needle, timeout_ms);
}

static bool lx_a11y_invoke(void *ctx, const char *label_hint, RosieCuRect rect_hint) {
    (void)ctx;
    const RosieCuA11yBackend *a11y = rosie_cu_a11y_backend();
    return a11y && a11y->invoke_action && a11y->invoke_action(label_hint, rect_hint);
}

static bool lx_a11y_set_text(void *ctx, const char *label_hint, RosieCuRect rect_hint, const char *text) {
    (void)ctx;
    const RosieCuA11yBackend *a11y = rosie_cu_a11y_backend();
    return a11y && a11y->set_text && a11y->set_text(label_hint, rect_hint, text);
}

static void lx_show_guide(void *ctx, RosieCuRect rect, const char *label, uint32_t duration_ms) {
    (void)ctx; (void)duration_ms;
    if (agent_debug_logs_enabled()) {
        char red[80] = "";
        agent_redact_snippet(label ? label : "", red, sizeof(red));
        fprintf(stderr, "rosie-agent: visual guide -> \"%.64s\" @(%d,%d %dx%d)\n",
                red, rect.x, rect.y, rect.w, rect.h);
    } else {
        fprintf(stderr, "rosie-agent: visual guide (len=%zu) @(%d,%d %dx%d)\n",
                label ? strlen(label) : 0u, rect.x, rect.y, rect.w, rect.h);
    }
    fflush(stderr);
}

static bool lx_get_cursor_pos(void *ctx, int32_t *x_out, int32_t *y_out);

static bool lx_poll_user_takeover(void *ctx) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la) return false;
    int32_t cx = -1, cy = -1;
    bool got_pos = lx_get_cursor_pos(la, &cx, &cy);
    pthread_mutex_lock(&la->presence_mu);
    if (got_pos) {
        (void)rosie_yield_check_pointer(&la->yield_guard, cx, cy, rosie_time_monotonic_us());
    }
    bool trig = rosie_yield_is_triggered(&la->yield_guard);
    pthread_mutex_unlock(&la->presence_mu);
    return trig;
}

static void lx_note_synthetic_pointer(void *ctx, int32_t x, int32_t y) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la) return;
    pthread_mutex_lock(&la->presence_mu);
    rosie_yield_note_synthetic(&la->yield_guard, x, y, rosie_time_monotonic_us());
    pthread_mutex_unlock(&la->presence_mu);
}

static void lx_set_llm_busy(void *ctx, bool busy) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la) return;
    pthread_mutex_lock(&la->presence_mu);
    rosie_stream_gate_set_llm_busy(&la->stream_gate, busy);
    pthread_mutex_unlock(&la->presence_mu);
}

/* Native 5 FPS Zero-Copy GPU Tile-Delta Streamer + Physical Cursor Yield Monitor.
 * Runs at 0.00% CPU/GPU when idle, pauses during llama.cpp decode, NEVER spawns grim! */
static void *presence_stream_thread(void *arg) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)arg;
    RosieCuTileHash *hashes = (RosieCuTileHash *)calloc(4096u, sizeof(RosieCuTileHash));
    if (!hashes) return NULL;

    while (!atomic_load(&la->stream_stop)) {
        bool active = false;
        bool should_cap = false;
        int64_t now = rosie_time_monotonic_us();

        pthread_mutex_lock(&la->presence_mu);
        active = la->stream_gate.session_active;
        if (active) {
            should_cap = rosie_stream_gate_should_capture(&la->stream_gate, now);
        }
        pthread_mutex_unlock(&la->presence_mu);

        if (!active) {
            rosie_sleep_ms(60);
            continue;
        }

        if (should_cap) {
            int32_t cx = -1, cy = -1;
            if (lx_get_cursor_pos(la, &cx, &cy)) {
                pthread_mutex_lock(&la->presence_mu);
                (void)rosie_yield_check_pointer(&la->yield_guard, cx, cy, rosie_time_monotonic_us());
                pthread_mutex_unlock(&la->presence_mu);
            }

            pthread_mutex_lock(&la->presence_mu);
            if (la->retina && la->retina_be && la->retina_be->acquire_tiles && !la->stream_gate.llm_busy) {
                RosieCuFrameMeta meta;
                memset(&meta, 0, sizeof(meta));
                uint32_t nt = la->retina_be->acquire_tiles(la->retina, 20u, &meta, hashes, 4096u);
                if (nt > 0u && meta.width > 0 && meta.height > 0) {
                    if (!la->tiles_inited || la->tiles.width != meta.width || la->tiles.height != meta.height) {
                        if (la->tiles_inited) rosie_cu_tiles_free(&la->tiles);
                        la->tiles_inited = rosie_cu_tiles_init(&la->tiles, meta.width, meta.height);
                    }
                    if (la->tiles_inited) {
                        rosie_cu_tiles_update(&la->tiles, &meta, hashes, nt);
                        uint32_t meaningful = la->tiles.n_dirty > la->tiles.n_cyclic
                            ? (la->tiles.n_dirty - la->tiles.n_cyclic) : 0u;
                        la->tile_frame_seq++;
                        rosie_stream_gate_note_frame(&la->stream_gate, rosie_time_monotonic_us(),
                                                     meaningful, (RosieCuRect){ 0, 0, meta.width, meta.height });
                    }
                }
            }
            pthread_mutex_unlock(&la->presence_mu);
        }
        rosie_sleep_ms(40);
    }

    free(hashes);
    return NULL;
}

/* Stuck-Only Tiered Planner Escalation (model-agnostic OpenAI-compatible endpoint).
 * Fires ONLY on a single stuck step (`unchanged_streak >= 2` or `backstep_count >= 1`). */
static bool lx_decide_escalate(void *ctx, const char *sys_prompt, const char *user_prompt,
                               char *raw_out, size_t raw_cap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !sys_prompt || !user_prompt || !raw_out || raw_cap == 0u) return false;
    raw_out[0] = '\0';

    /* Milestone 84: First try pluggable ROSIE_MROLE_ESCALATE via persistent keep-alive router! */
    pthread_mutex_lock(&la->infer_mu);
    (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
    bool has_esc_role = rosie_infer_role_uses_remote(&la->infer, ROSIE_MROLE_ESCALATE);
    pthread_mutex_unlock(&la->infer_mu);
    if (has_esc_role) {
        size_t ulen = strlen(user_prompt);
        size_t red_cap = ulen * 2u + 256u;
        char *red_prompt = (char *)malloc(red_cap);
        if (red_prompt) {
            uint32_t redacted_n = 0u;
            (void)rosie_privacy_redact_text(user_prompt, red_prompt, red_cap, &redacted_n);
            RosieInferRequest ireq;
            memset(&ireq, 0, sizeof(ireq));
            ireq.system_prompt      = sys_prompt;
            ireq.user_prompt        = red_prompt;
            ireq.default_temp       = 0.0f;
            ireq.default_max_tokens = 256;
            ireq.stream             = false;
            ireq.want_json          = true;
            ireq.incognito          = rosie_linux_agent_is_incognito(la);
            ireq.auto_hush          = agent_privacy_is_hushed_or_incognito(la);
            RosieInferResult ires;
            rosie_infer_result_init(&ires);
            pthread_mutex_lock(&la->infer_mu);
            bool eok = rosie_infer_run_role(&la->infer, ROSIE_MROLE_ESCALATE, &ireq, &ires);
            pthread_mutex_unlock(&la->infer_mu);
            free(red_prompt);
            if (eok && ires.text.data && ires.text.data[0]) {
                rosie_strlcpy(raw_out, ires.text.data, raw_cap);
                fprintf(stderr, "rosie-agent: decide_escalate [remote:%s/%s] -> %zuB\n",
                        ires.used_provider_id, ires.used_wire_model, ires.text.len);
                fflush(stderr);
                rosie_infer_result_clear(&ires);
                return true;
            }
            rosie_infer_result_clear(&ires);
        }
    }

    pthread_mutex_lock(&la->cfg_mu);
    char url[256] = "", model[128] = "", apikey[256] = "";
    if (la->cfg.agent_escalate_url)     rosie_strlcpy(url, la->cfg.agent_escalate_url, sizeof(url));
    if (la->cfg.agent_escalate_model)   rosie_strlcpy(model, la->cfg.agent_escalate_model, sizeof(model));
    if (la->cfg.agent_escalate_api_key) rosie_strlcpy(apikey, la->cfg.agent_escalate_api_key, sizeof(apikey));
    pthread_mutex_unlock(&la->cfg_mu);

    if (!url[0] || !model[0]) {
        rosie_secure_zero(apikey, sizeof(apikey));
        return false;
    }

    /* Redact PII & secrets locally BEFORE sending any prompt off-box! */
    size_t ulen = strlen(user_prompt);
    size_t red_cap = ulen * 2u + 256u;
    char *red_prompt = (char *)malloc(red_cap);
    if (!red_prompt) {
        rosie_secure_zero(apikey, sizeof(apikey));
        return false;
    }
    uint32_t redacted_n = 0u;
    (void)rosie_privacy_redact_text(user_prompt, red_prompt, red_cap, &redacted_n);

    RosieStr body;
    rosie_str_init(&body, strlen(sys_prompt) + strlen(red_prompt) + 256u);
    rosie_str_append(&body, "{\"model\":\"");
    rosie_json_append_escaped(&body, model);
    rosie_str_append(&body, "\",\"temperature\":0,\"max_tokens\":256,\"messages\":[{\"role\":\"system\",\"content\":\"");
    rosie_json_append_escaped(&body, sys_prompt);
    rosie_str_append(&body, "\"},{\"role\":\"user\",\"content\":\"");
    rosie_json_append_escaped(&body, red_prompt);
    rosie_str_append(&body, "\"}]}");
    free(red_prompt);

    char rt_dir[256] = "";
    if (!agent_secure_runtime_dir(rt_dir, sizeof(rt_dir))) {
        rosie_str_clear(&body);
        rosie_secure_zero(apikey, sizeof(apikey));
        return false;
    }
    char req_path[320];
    snprintf(req_path, sizeof(req_path), "%s/rosie-escalate-%ld.json", rt_dir, (long)getpid());
    int rfd = open(req_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    bool wrote = false;
    if (rfd >= 0) {
        const char *bdata = body.data ? body.data : "{}";
        size_t blen = body.data ? body.len : 2u;
        size_t off = 0u;
        wrote = true;
        while (off < blen) {
            ssize_t nw = write(rfd, bdata + off, blen - off);
            if (nw > 0) off += (size_t)nw;
            else if (nw < 0 && errno == EINTR) continue;
            else { wrote = false; break; }
        }
        close(rfd);
    }
    rosie_str_clear(&body);
    if (!wrote) {
        (void)unlink(req_path);
        rosie_secure_zero(apikey, sizeof(apikey));
        return false;
    }

    char data_arg[340];
    snprintf(data_arg, sizeof(data_arg), "@%s", req_path);

    int rc = -1;
    g_autofree char *resp = NULL;
    if (apikey[0]) {
        /* Pass Authorization header strictly via `curl --config -` stdin pipe (NEVER on argv!). */
        char cfg_stdin[640];
        size_t pos = 0u;
        const char *pfx = "header = \"Authorization: Bearer ";
        size_t pfx_len = strlen(pfx);
        memcpy(cfg_stdin, pfx, pfx_len);
        pos = pfx_len;
        for (size_t i = 0u; apikey[i] && pos + 3u < sizeof(cfg_stdin); i++) {
            unsigned char c = (unsigned char)apikey[i];
            if (c < 0x20u || c == 0x7fu) continue;
            if (c == '"' || c == '\\') cfg_stdin[pos++] = '\\';
            cfg_stdin[pos++] = (char)c;
        }
        cfg_stdin[pos++] = '"';
        cfg_stdin[pos++] = '\n';
        cfg_stdin[pos]   = '\0';

        const char *argv_auth[] = {
            "curl", "-sS", "--max-time", "20", "--config", "-",
            "-H", "Content-Type: application/json",
            "-d", data_arg, url, NULL
        };
        resp = agent_spawn_curl_with_stdin_config(argv_auth, cfg_stdin, &rc);
        rosie_secure_zero(cfg_stdin, sizeof(cfg_stdin));
    } else {
        const char *argv_noauth[] = {
            "curl", "-sS", "--max-time", "20", "-H", "Content-Type: application/json",
            "-d", data_arg, url, NULL
        };
        resp = spawn_capture_stdout(argv_noauth, &rc);
    }
    rosie_secure_zero(apikey, sizeof(apikey));
    (void)unlink(req_path);
    if (rc != 0 || !resp || !*resp) return false;

    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, resp, -1, NULL)) return false;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return false;
    JsonObject *obj = json_node_get_object(root);
    if (!json_object_has_member(obj, "choices")) return false;
    JsonArray *choices = json_object_get_array_member(obj, "choices");
    if (!choices || json_array_get_length(choices) == 0u) return false;
    JsonObject *c0 = json_array_get_object_element(choices, 0u);
    if (!c0 || !json_object_has_member(c0, "message")) return false;
    JsonObject *msg = json_object_get_object_member(c0, "message");
    if (!msg || !json_object_has_member(msg, "content")) return false;
    const char *content = json_object_get_string_member(msg, "content");
    if (!content || !*content) return false;

    rosie_strlcpy(raw_out, content, raw_cap);
    if (agent_debug_logs_enabled()) {
        char red[220] = "";
        agent_redact_snippet(raw_out, red, sizeof(red));
        fprintf(stderr, "rosie-agent: decide_escalate [%s] -> %.200s\n", model, red);
    } else {
        fprintf(stderr, "rosie-agent: decide_escalate [%s] -> %zuB\n", model, strlen(raw_out));
    }
    fflush(stderr);
    return true;
}

static bool lx_get_cursor_pos(void *ctx, int32_t *x_out, int32_t *y_out) {
    (void)ctx;
    if (!x_out || !y_out) return false;
    const char *argv[] = { "hyprctl", "cursorpos", NULL };
    int rc = -1;
    g_autofree char *out = spawn_hypr_capture_stdout(argv, &rc);
    if (rc != 0 || !out) return false;
    int cx = -1, cy = -1;
    if (sscanf(out, "%d , %d", &cx, &cy) == 2 || sscanf(out, "%d,%d", &cx, &cy) == 2) {
        if (cx >= 0 && cy >= 0) {
            *x_out = (int32_t)cx;
            *y_out = (int32_t)cy;
            return true;
        }
    }
    return false;
}

static void on_dbus_notif_action(uint32_t notif_id, const char *action_id, void *user) {
    (void)notif_id;
    RosieLinuxAgent *la = (RosieLinuxAgent *)user;
    if (!la || !action_id) return;
    if (strcmp(action_id, "approve") == 0)      rosie_linux_agent_approve(la);
    else if (strcmp(action_id, "deny") == 0)    rosie_linux_agent_deny(la);
    else if (strcmp(action_id, "stop") == 0)    rosie_linux_agent_stop(la);
}

static void lx_notify_user(void *ctx, const char *title, const char *body,
                           bool urgent, bool with_confirm_buttons) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la) return;
    const RosieOsServices *os = rosie_os_services();
    if (!os || !os->notify_send) return;
    if (la->last_notif_id && os->notify_close) {
        os->notify_close(la->last_notif_id);
        la->last_notif_id = 0u;
    }

    RosieNotifyAction confirm_acts[3] = {
        { .id = "approve", .label = "Approve" },
        { .id = "deny",    .label = "Deny" },
        { .id = "stop",    .label = "Stop Agent" },
    };
    RosieNotifyAction stop_act[1] = {
        { .id = "stop", .label = "Stop Agent" },
    };

    la->last_notif_id = os->notify_send(
        title ? title : "Rosie Agent",
        body ? body : "",
        urgent ? ROSIE_NOTIFY_CRITICAL : ROSIE_NOTIFY_NORMAL,
        with_confirm_buttons ? confirm_acts : stop_act,
        with_confirm_buttons ? 3u : 1u,
        on_dbus_notif_action,
        la
    );
}

typedef struct {
    RosieLinuxAgent   *la;
    guint              src_id;
    RosieAgentSnapshot snap;
} UiDispatchMsg;

static void agent_untrack_ui_idle_id(RosieLinuxAgent *la, guint id) {
    if (!la || id == 0u) return;
    pthread_mutex_lock(&la->ui_mu);
    for (size_t i = 0u; i < la->ui_idle_count; i++) {
        if (la->ui_idle_ids[i] == id) {
            la->ui_idle_ids[i] = la->ui_idle_ids[la->ui_idle_count - 1u];
            la->ui_idle_count--;
            break;
        }
    }
    pthread_mutex_unlock(&la->ui_mu);
}

static gboolean dispatch_ui_snap_main(gpointer data) {
    UiDispatchMsg *m = (UiDispatchMsg *)data;
    if (m && m->la) {
        agent_untrack_ui_idle_id(m->la, m->src_id);
        if (!atomic_load(&m->la->shutting_down) && m->la->ui_cb) {
            m->la->ui_cb(&m->snap, m->la->ui_userdata);
        }
    }
    g_free(m);
    return G_SOURCE_REMOVE;
}

/* ---------- Drop A/B: Terminal Read, C17 OCR, Cycle-Filtered Watch & Toolbelt ---------- */

static void ensure_ocr_init_locked(RosieLinuxAgent *la) {
    la->ocr_last_used_us = rosie_time_monotonic_us();
    if (la->ocr_tried) return;
    la->ocr_tried = true;
    la->ocr_be = rosie_cu_ocr_backend();
    if (la->ocr_be && la->ocr_be->create) {
        la->ocr = la->ocr_be->create(NULL);
    }
}

bool rosie_linux_agent_reclaim_idle(RosieLinuxAgent *la, uint32_t idle_secs) {
    if (!la || idle_secs == 0u || atomic_load(&la->shutting_down)) return false;
    bool unloaded = false;
    int64_t now = rosie_time_monotonic_us();
    pthread_mutex_lock(&la->ocr_mu);
    if (la->ocr && la->ocr_last_used_us > 0 && now >= la->ocr_last_used_us &&
        (now - la->ocr_last_used_us) >= (int64_t)idle_secs * 1000000LL) {
        if (la->ocr_be && la->ocr_be->destroy) {
            la->ocr_be->destroy(la->ocr);
        }
        la->ocr = NULL;
        la->ocr_tried = false;
        la->ocr_last_used_us = 0;
        unloaded = true;
    }
    pthread_mutex_unlock(&la->ocr_mu);
    if (unloaded) {
        rosie_mem_trim();
        fprintf(stderr, "rosie-ocr: idle timeout (%us) — unloaded PP-OCRv4 ONNX to reclaim RAM\n", idle_secs);
        fflush(stderr);
    }
    return unloaded;
}

/* Note: caller holds `la->toolbelt_mu` when invoking `rosie_cu_tool_*` which invokes `tb_host_capture`. */
static bool tb_host_capture(void *ctx, const uint8_t **rgba_out, int32_t *w_out, int32_t *h_out,
                            int32_t *stride_out, uint64_t *ts_us_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || atomic_load(&la->stop_watch) || atomic_load(&la->shutting_down)) return false;
    uint8_t *rgb = NULL;
    int32_t w = 0, h = 0;
    if (!capture_rgb_via_grim(&rgb, &w, &h)) return false;

    size_t need = (size_t)w * (size_t)h * 4u;
    if (la->tb_rgba_cap < need) {
        uint8_t *nb = (uint8_t *)realloc(la->tb_rgba, need);
        if (!nb) { free(rgb); return false; }
        la->tb_rgba = nb;
        la->tb_rgba_cap = need;
    }
    size_t npix = (size_t)w * (size_t)h;
    for (size_t i = 0; i < npix; i++) {
        la->tb_rgba[i * 4u + 0u] = rgb[i * 3u + 0u];
        la->tb_rgba[i * 4u + 1u] = rgb[i * 3u + 1u];
        la->tb_rgba[i * 4u + 2u] = rgb[i * 3u + 2u];
        la->tb_rgba[i * 4u + 3u] = 255u;
    }
    agent_swap_last_rgb(la, rgb, w, h, false, true);

    *rgba_out = la->tb_rgba;
    *w_out = w;
    *h_out = h;
    *stride_out = w * 4;
    *ts_us_out = (uint64_t)rosie_time_monotonic_us();
    return true;
}

static bool tb_host_move(void *ctx, int32_t x, int32_t y) {
    lx_note_synthetic_pointer(ctx, x, y);
    const RosieCuInputBackend *in = rosie_cu_input_backend();
    bool ok = in && in->click && in->click(x, y, 0, false);
    if (ok) lx_note_synthetic_pointer(ctx, x, y);
    return ok;
}

static bool tb_host_scroll(void *ctx, int32_t x, int32_t y, int32_t dy) {
    lx_note_synthetic_pointer(ctx, x, y);
    const RosieCuInputBackend *in = rosie_cu_input_backend();
    bool ok = in && in->scroll && in->scroll(x, y, 0, dy);
    if (ok) lx_note_synthetic_pointer(ctx, x, y);
    return ok;
}

static uint32_t tb_host_ocr_roi(void *ctx, const uint8_t *rgba, int32_t fw, int32_t fh,
                                int32_t stride, RosieCuRect roi, RosieSceneGraph *scene_io) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la) return 0u;
    pthread_mutex_lock(&la->ocr_mu);
    ensure_ocr_init_locked(la);
    uint32_t n = (la->ocr && la->ocr_be && la->ocr_be->extract_roi)
        ? la->ocr_be->extract_roi(la->ocr, rgba, fw, fh, stride, roi, scene_io) : 0u;
    pthread_mutex_unlock(&la->ocr_mu);
    return n;
}

static bool tb_host_a11y_roi(void *ctx, RosieCuRect roi, RosieSceneGraph *scene_io) {
    (void)ctx; (void)roi;
    const RosieCuA11yBackend *a11y = rosie_cu_a11y_backend();
    return a11y && a11y->snapshot_focused && a11y->snapshot_focused(scene_io, 48u);
}

static void tb_host_sleep(void *ctx, uint32_t ms) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    uint32_t left = ms;
    while (left > 0u) {
        if (la && (atomic_load(&la->stop_watch) || atomic_load(&la->shutting_down))) break;
        uint32_t step = left > 50u ? 50u : left;
        rosie_sleep_ms((int)step);
        left -= step;
    }
}

static const RosieCuToolHost k_agent_tb_host = {
    .name          = "linux-agent-toolbelt",
    .capture_frame = tb_host_capture,
    .move_pointer  = tb_host_move,
    .scroll_wheel  = tb_host_scroll,
    .ocr_roi       = tb_host_ocr_roi,
    .a11y_roi      = tb_host_a11y_roi,
    .sleep_ms      = tb_host_sleep,
};

static void ensure_toolbelt_init_locked(RosieLinuxAgent *la) {
    if (la->tb_inited) return;
    la->tb_inited = true;
    int32_t tw = 2560, th = 1440;
    pthread_mutex_lock(&la->perception_mu);
    if (la->last_w > 0) tw = la->last_w;
    if (la->last_h > 0) th = la->last_h;
    pthread_mutex_unlock(&la->perception_mu);

    pthread_mutex_lock(&la->presence_mu);
    if (!la->tiles_inited) {
        la->tiles_inited = rosie_cu_tiles_init(&la->tiles, tw, th);
    }
    RosieCuTileEngine *tiles_ptr = la->tiles_inited ? &la->tiles : NULL;
    pthread_mutex_unlock(&la->presence_mu);

    rosie_cu_tracker_init(&la->tracker);
    rosie_cu_mem_init(&la->tb_mem);
    rosie_cu_exec_init(&la->tb_exec, rosie_cu_input_backend());
    rosie_cu_tools_init(&la->toolbelt, &k_agent_tb_host, la,
                        tiles_ptr, &la->tracker, &la->tb_mem, &la->tb_exec);
    if (la->icon_atlas_path[0]) {
        (void)rosie_cu_atlas_load(&la->toolbelt.icon_atlas, la->icon_atlas_path);
    }
}

static void copy_tail_compact(const char *src, char *out, size_t cap) {
    if (!src || !out || cap == 0) return;
    size_t len = strlen(src);
    const char *start = (len + 1u > cap) ? (src + len - (cap - 1u)) : src;
    rosie_strlcpy(out, start, cap);
    rosie_str_trim_inplace(out);
}

static char *capture_raw_terminal_text(const char *app) {
    if (!app || !rosie_cu_app_is_terminal(app)) return NULL;

    if (g_ascii_strncasecmp(app, "kitty", 5) == 0) {
        int rc = -1;
        const char *argv[] = { "timeout", "1", "kitty", "@", "get-text", "--extent=screen", NULL };
        char *txt = spawn_capture_stdout(argv, &rc);
        if (rc == 0 && txt && *txt) return txt;
        g_free(txt);
    }
    if (strstr(app, "wezterm") != NULL) {
        int rc = -1;
        const char *argv[] = { "timeout", "1", "wezterm", "cli", "get-text", NULL };
        char *txt = spawn_capture_stdout(argv, &rc);
        if (rc == 0 && txt && *txt) return txt;
        g_free(txt);
    }
    /* Universal fallback: active tmux pane if running inside tmux */
    {
        int rc = -1;
        const char *argv[] = { "timeout", "1", "tmux", "capture-pane", "-p", "-S", "-60", NULL };
        char *txt = spawn_capture_stdout(argv, &rc);
        if (rc == 0 && txt && *txt) return txt;
        g_free(txt);
    }
    return NULL;
}

static bool lx_read_terminal(void *ctx, char *out, size_t cap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !out || cap == 0u) return false;
    out[0] = '\0';

    char hush_reason[64] = "";
    if (agent_active_window_is_sensitive(hush_reason, sizeof(hush_reason))) {
        fprintf(stderr, "rosie-privacy: auto-hush active (%s) — blocking terminal read\n",
                hush_reason[0] ? hush_reason : "sensitive window");
        return false;
    }

    char app[96] = "";
    agent_last_app_id(la, app, sizeof(app));
    g_autofree char *raw = capture_raw_terminal_text(app);
    if (!raw || !*raw) return false;

    pthread_mutex_lock(&la->perception_mu);
    if (strcmp(la->term_last_app, app) != 0) {
        rosie_cu_term_reset(&la->term_trk);
        rosie_strlcpy(la->term_last_app, app, sizeof(la->term_last_app));
    }

    /* Strip ANSI/OSC/spinners and extract clean only-new-lines delta (or clean tail if quiet) */
    char delta[1024] = "";
    RosieCuTermUpdate upd = rosie_cu_term_update(&la->term_trk, raw, delta, sizeof(delta));
    if (upd.has_delta && delta[0]) {
        copy_tail_compact(delta, out, cap);
    } else {
        (void)rosie_cu_term_tail(&la->term_trk, 18u, out, cap);
    }
    pthread_mutex_unlock(&la->perception_mu);
    return out[0] != '\0';
}

static uint32_t lx_ocr_scene(void *ctx, RosieSceneGraph *scene_io) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !scene_io) return 0u;
    uint8_t *rgb = NULL;
    int32_t w = 0, h = 0;
    if (capture_rgb_veiled(la, &rgb, &w, &h) && rgb && w > 0 && h > 0) {
        size_t bytes = (size_t)w * (size_t)h * 3u;
        uint8_t *dup = (uint8_t *)malloc(bytes);
        if (dup) {
            memcpy(dup, rgb, bytes);
            agent_swap_last_rgb(la, dup, w, h, true, true);
        }
    } else {
        free(rgb);
        rgb = NULL;
        if (!agent_copy_last_rgb(la, &rgb, &w, &h, NULL, NULL)) {
            return 0u;
        }
    }
    if (!rgb || w <= 0 || h <= 0) { free(rgb); return 0u; }
    pthread_mutex_lock(&la->ocr_mu);
    ensure_ocr_init_locked(la);
    uint32_t n = 0u;
    if (la->ocr && la->ocr_be && la->ocr_be->extract_roi) {
        RosieCuRect full = { 0, 0, w, h };
        n = la->ocr_be->extract_roi(la->ocr, rgb, w, h, w * 3, full, scene_io);
    }
    pthread_mutex_unlock(&la->ocr_mu);
    free(rgb);
    return n;
}

static bool lx_look_screen(void *ctx, const char *question, const RosieCuRect *roi_opt,
                           char *answer_out, size_t answer_cap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !answer_out || answer_cap == 0u) return false;
    answer_out[0] = '\0';

    char hush_reason[64] = "";
    if (agent_active_window_is_sensitive(hush_reason, sizeof(hush_reason))) {
        fprintf(stderr, "rosie-privacy: auto-hush active (%s) — blocking screen look\n",
                hush_reason[0] ? hush_reason : "sensitive window");
        return false;
    }

    /* Capture fresh 100% unobstructed desktop without Rosie's own HUD overlays! */
    uint8_t *owned_rgb = NULL;
    int32_t sw = 0, sh = 0;
    if (!capture_rgb_veiled(la, &owned_rgb, &sw, &sh) || !owned_rgb || sw <= 0 || sh <= 0) {
        free(owned_rgb);
        owned_rgb = NULL;
        if (!agent_copy_last_rgb(la, &owned_rgb, &sw, &sh, NULL, NULL) || !owned_rgb || sw <= 0 || sh <= 0) {
            free(owned_rgb);
            return false;
        }
    }

    VoxConfig cfg_copy;
    agent_clone_config(la, &cfg_copy);

    /* Determine crop rect: either padded `roi_opt` (for WATCH changed_roi) or 100% full screen */
    int32_t cx0 = 0, cy0 = 0, cx1 = sw, cy1 = sh;
    if (roi_opt && roi_opt->w >= 32 && roi_opt->h >= 24) {
        cx0 = roi_opt->x - 48; if (cx0 < 0) cx0 = 0;
        cy0 = roi_opt->y - 48; if (cy0 < 0) cy0 = 0;
        cx1 = roi_opt->x + roi_opt->w + 48; if (cx1 > sw) cx1 = sw;
        cy1 = roi_opt->y + roi_opt->h + 48; if (cy1 > sh) cy1 = sh;
    }
    int32_t cw = cx1 - cx0;
    int32_t ch = cy1 - cy0;
    if (cw < 16 || ch < 16) { vox_config_clear(&cfg_copy); free(owned_rgb); return false; }

    /* Extract crop into contiguous RGB buffer */
    uint8_t *crop_rgb = (uint8_t *)malloc((size_t)cw * (size_t)ch * 3u);
    if (!crop_rgb) { vox_config_clear(&cfg_copy); free(owned_rgb); return false; }
    for (int32_t y = 0; y < ch; y++) {
        const uint8_t *row_in = owned_rgb + ((size_t)(cy0 + y) * (size_t)sw + (size_t)cx0) * 3u;
        uint8_t *row_out = crop_rgb + ((size_t)y * (size_t)cw) * 3u;
        memcpy(row_out, row_in, (size_t)cw * 3u);
    }
    free(owned_rgb);
    owned_rgb = NULL;

    /* Run local PP-OCRv4 (0 MB VRAM) on the UNSCALED full-res crop BEFORE downscaling so
     * Gemma 4 gets exact verbatim code, numbers, panel metrics, and titles without guessing! */
    RosieStr ocr_ctx;
    rosie_str_init(&ocr_ctx, 512);
    if (cfg_copy.agent_ocr_enabled) {
        RosieSceneGraph *osc = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
        if (osc) {
            rosie_scene_init(osc, 1u, cw, ch, "desktop", "look_ocr", 0u);
            RosieCuRect full_crop = { 0, 0, cw, ch };
            uint32_t on = 0u;
            pthread_mutex_lock(&la->ocr_mu);
            ensure_ocr_init_locked(la);
            if (la->ocr && la->ocr_be && la->ocr_be->extract_roi) {
                on = la->ocr_be->extract_roi(la->ocr, crop_rgb, cw, ch, cw * 3, full_crop, osc);
            }
            pthread_mutex_unlock(&la->ocr_mu);
            if (on > 0u) {
                /* Simple top-to-bottom (16px row band), left-to-right reading order */
                uint32_t idx[ROSIE_SCENE_MAX_NODES];
                uint32_t cnt = osc->n_nodes;
                for (uint32_t i = 0; i < cnt; i++) idx[i] = i;
                for (uint32_t i = 1; i < cnt; i++) {
                    uint32_t key = idx[i];
                    int32_t ky = osc->nodes[key].rect.y / 18;
                    int32_t kx = osc->nodes[key].rect.x;
                    uint32_t j = i;
                    while (j > 0) {
                        int32_t py = osc->nodes[idx[j - 1u]].rect.y / 18;
                        int32_t px = osc->nodes[idx[j - 1u]].rect.x;
                        if (py < ky || (py == ky && px <= kx)) break;
                        idx[j] = idx[j - 1u];
                        j--;
                    }
                    idx[j] = key;
                }
                int32_t prev_band = -1;
                for (uint32_t i = 0; i < cnt && ocr_ctx.len < 1400u; i++) {
                    const RosieSceneNode *nd = &osc->nodes[idx[i]];
                    if (!nd->label[0]) continue;
                    int32_t band = nd->rect.y / 18;
                    if (ocr_ctx.len > 0u) {
                        rosie_str_append(&ocr_ctx, (band != prev_band) ? "\n" : " | ");
                    }
                    rosie_str_append(&ocr_ctx, nd->label);
                    prev_band = band;
                }
            }
            free(osc);
        }
    }

    /* Aspect-preserving resize to <= 1440 px max edge (uses Gemma 4's crisp 1120 vision tokens!) */
    int32_t dw = cw, dh = ch;
    const int32_t max_edge = 1440;
    if (dw > max_edge || dh > max_edge) {
        if (dw >= dh) {
            dh = (int32_t)((int64_t)dh * max_edge / dw);
            dw = max_edge;
        } else {
            dw = (int32_t)((int64_t)dw * max_edge / dh);
            dh = max_edge;
        }
        if (dw < 32) dw = 32;
        if (dh < 32) dh = 32;
    }

    uint8_t *vbuf = (uint8_t *)malloc((size_t)dw * (size_t)dh * 3u);
    if (!vbuf) { vox_config_clear(&cfg_copy); free(crop_rgb); rosie_str_clear(&ocr_ctx); return false; }
    bool r_ok = rosie_cu_rgb_resize_bilinear(crop_rgb, cw, ch, vbuf, dw, dh);
    free(crop_rgb);
    if (!r_ok) { vox_config_clear(&cfg_copy); free(vbuf); rosie_str_clear(&ocr_ctx); return false; }

    /* Also capture lossless ordered DOM visible text when viewing a bridged browser full-screen
     * (<15ms, catches exact list/table/track order that visual crops might compress!). */
    char dom_txt[1200] = "";
    if (!roi_opt && la->bridge && rosie_cu_bridge_connected(la->bridge)) {
        VoxWindowContext wctx_l = {0};
        vox_compositor_query_active(&wctx_l);
        bool is_br = rosie_cu_app_is_browser(wctx_l.app_class);
        bool sens_br = rosie_privacy_is_sensitive_window(wctx_l.app_class, wctx_l.title, NULL, 0u);
        vox_compositor_clear(&wctx_l);
        if (is_br && !sens_br) {
            (void)rosie_cu_bridge_read_text(la->bridge, dom_txt, sizeof(dom_txt), 250);
        }
    }

    bool got = false;
#ifdef ROSIE_HAS_MTMD
    static const char *const k_look_sys =
        "You are Rosie's eyes looking directly at the user's live desktop screenshot. "
        "Use EXACT_VISIBLE_TEXT (verbatim full-res OCR) and PAGE_DOM_TEXT (when present) together with the image so every title, list item, track order, number, code line, and metric is 100% accurate. "
        "Remember standard UI icon polarity: a visible Play triangle icon means media is currently PAUSED; a visible Pause bars icon means media is currently PLAYING. "
        "Answer the user's question directly and naturally in 1 to 3 concise spoken sentences. "
        "Plain prose only: no markdown, no bullets, no brackets, and NEVER invent values or names that are not actually visible.";
    const char *q = (question && *question) ? question : "Describe what is currently shown on screen.";
    RosieStr full_q;
    rosie_str_init(&full_q, 3072);
    rosie_str_append_fmt(&full_q, "USER_QUESTION: %s", q);
    if (dom_txt[0]) {
        rosie_str_append_fmt(&full_q, "\n\nPAGE_DOM_TEXT:\n%s", dom_txt);
    }
    if (ocr_ctx.data && ocr_ctx.len > 0u) {
        rosie_str_append_fmt(&full_q, "\n\nEXACT_VISIBLE_TEXT:\n%s", ocr_ctx.data);
    }
    double tot_ms = 0.0;
    char vresp[1024] = "";
    bool vok = lx_ask_multimodal_vision(la, &cfg_copy, vbuf, dw, dh, dw, dh, 0,
                                        k_look_sys, full_q.data ? full_q.data : q,
                                        0.0f, 260, vresp, sizeof(vresp), &tot_ms);
    rosie_str_clear(&full_q);
    if (vok && vresp[0]) {
        rosie_str_trim_inplace(vresp);
        /* Strip stray markdown stars/backticks for clean TTS speech */
        size_t o = 0;
        for (const char *p = vresp; *p && o + 1u < answer_cap; p++) {
            if (*p == '*' || *p == '`') continue;
            answer_out[o++] = (*p == '\n' || *p == '\r') ? ' ' : *p;
        }
        answer_out[o] = '\0';
        rosie_str_trim_inplace(answer_out);
        got = (answer_out[0] != '\0');
        if (agent_debug_logs_enabled()) {
            char red[140] = "";
            agent_redact_snippet(answer_out, red, sizeof(red));
            fprintf(stderr, "rosie-agent: look_screen(%dx%d, ocr=%zuB, %.0fms) -> %.120s\n",
                    dw, dh, ocr_ctx.len, tot_ms, red);
        } else {
            fprintf(stderr, "rosie-agent: look_screen(%dx%d, ocr=%zuB, %.0fms) -> %zuB\n",
                    dw, dh, ocr_ctx.len, tot_ms, strlen(answer_out));
        }
    }
#else
    (void)question;
#endif
    vox_config_clear(&cfg_copy);
    rosie_str_clear(&ocr_ctx);
    free(vbuf);
    return got;
}

static bool lx_watch_until_calm(void *ctx, uint32_t max_secs, RosieWatchCalmResult *res_out,
                                char *delta_summary_out, size_t delta_cap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !res_out) return false;
    memset(res_out, 0, sizeof(*res_out));
    if (delta_summary_out && delta_cap > 0) delta_summary_out[0] = '\0';

    char last_app[96] = "";
    agent_last_app_id(la, last_app, sizeof(last_app));

    /* Fast deterministic Terminal Prompt-Idle + New-Lines-Only Watcher (0 OCR, 0 spinner false positives!) */
    if (rosie_cu_app_is_terminal(last_app) && !agent_active_window_is_sensitive(NULL, 0u)) {
        g_autofree char *probe = capture_raw_terminal_text(last_app);
        if (probe && *probe) {
            RosieCuTermTracker wtrk;
            rosie_cu_term_init(&wtrk);
            (void)rosie_cu_term_update(&wtrk, probe, NULL, 0u);

            RosieStr acc;
            rosie_str_init(&acc, 512);
            uint32_t total_new = 0u;
            uint32_t poll_ms = 350u;
            uint32_t max_iters = (max_secs * 1000u) / poll_ms;
            if (max_iters < 3u) max_iters = 3u;
            int64_t t0 = rosie_time_monotonic_us();

            for (uint32_t it = 0u; it < max_iters && !atomic_load(&la->stop_watch) && !atomic_load(&la->shutting_down); it++) {
                tb_host_sleep(la, poll_ms);
                if (agent_active_window_is_sensitive(NULL, 0u)) break;
                g_autofree char *raw = capture_raw_terminal_text(last_app);
                if (!raw || !*raw) continue;
                char step_delta[512] = "";
                RosieCuTermUpdate upd = rosie_cu_term_update(&wtrk, raw, step_delta, sizeof(step_delta));
                if (upd.has_delta && step_delta[0]) {
                    if (acc.len > 0u) rosie_str_append_char(&acc, '\n');
                    rosie_str_append(&acc, step_delta);
                    total_new += upd.new_lines;
                }
                if (upd.settled && (total_new > 0u || it >= 2u)) {
                    res_out->settled = true;
                    break;
                }
            }
            res_out->semantic_events = total_new;
            res_out->elapsed_ms = (uint32_t)((rosie_time_monotonic_us() - t0) / 1000);
            if (delta_summary_out && delta_cap > 0u) {
                if (acc.len > 0u && acc.data) {
                    copy_tail_compact(acc.data, delta_summary_out, delta_cap);
                } else {
                    (void)rosie_cu_term_tail(&wtrk, 12u, delta_summary_out, delta_cap);
                }
            }
            rosie_str_clear(&acc);
            return true;
        }
    }

    uint32_t poll_ms = 400u;
    uint32_t max_frames = (max_secs * 1000u) / poll_ms;
    if (max_frames < 5u) max_frames = 5u;
    if (max_frames > 150u) max_frames = 150u;

    int32_t fw = 2560, fh = 1440;
    pthread_mutex_lock(&la->perception_mu);
    if (la->last_w > 0) fw = la->last_w;
    if (la->last_h > 0) fh = la->last_h;
    pthread_mutex_unlock(&la->perception_mu);
    RosieCuRect watch_roi = { 0, 0, fw, fh };

    pthread_mutex_lock(&la->toolbelt_mu);
    ensure_toolbelt_init_locked(la);
    *res_out = rosie_cu_tool_watch_until_calm(&la->toolbelt, watch_roi, 6u, max_frames, poll_ms);
    pthread_mutex_unlock(&la->toolbelt_mu);

    /* Extract concise summary strictly from what ACTUALLY changed (`changed_roi`), never top-bar gibberish! */
    if (delta_summary_out && delta_cap > 0) {
        if (!lx_read_terminal(la, delta_summary_out, delta_cap)) {
            const RosieCuRect *roi = (res_out->changed_roi.w >= 32 && res_out->changed_roi.h >= 20)
                                   ? &res_out->changed_roi : NULL;
            if (!lx_look_screen(
                    la,
                    "Read and concisely summarize the newly appeared reply, message, or update shown here in 1 to 2 plain spoken sentences.",
                    roi, delta_summary_out, delta_cap)) {
                uint8_t *snap_rgb = NULL;
                int32_t sw = 0, sh = 0;
                if (roi && agent_copy_last_rgb(la, &snap_rgb, &sw, &sh, NULL, NULL) && snap_rgb) {
                    RosieSceneGraph sc;
                    memset(&sc, 0, sizeof(sc));
                    uint32_t on = 0u;
                    pthread_mutex_lock(&la->ocr_mu);
                    ensure_ocr_init_locked(la);
                    if (la->ocr && la->ocr_be && la->ocr_be->extract_roi) {
                        on = la->ocr_be->extract_roi(la->ocr, snap_rgb, sw, sh, sw * 3, *roi, &sc);
                    }
                    pthread_mutex_unlock(&la->ocr_mu);
                    free(snap_rgb);
                    if (on > 0u) {
                        RosieStr s;
                        rosie_str_init(&s, 256);
                        uint32_t take = sc.n_nodes < 8u ? sc.n_nodes : 8u;
                        for (uint32_t i = 0; i < take; i++) {
                            if (i > 0u) rosie_str_append(&s, " ");
                            rosie_str_append(&s, sc.nodes[i].label);
                        }
                        rosie_strlcpy(delta_summary_out, s.data ? s.data : "", delta_cap);
                        rosie_str_clear(&s);
                    }
                }
            }
        }
    }
    return true;
}

static void lx_inhibit_sleep(void *ctx, bool enable, const char *reason) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    const RosieOsServices *os = rosie_os_services();
    if (!la || !os) return;
    if (enable) {
        if (la->sleep_cookie == 0u && os->inhibit_sleep_acquire) {
            la->sleep_cookie = os->inhibit_sleep_acquire(reason ? reason : "Rosie Agent");
        }
    } else if (la->sleep_cookie != 0u && os->inhibit_sleep_release) {
        os->inhibit_sleep_release(la->sleep_cookie);
        la->sleep_cookie = 0u;
    }
}

static bool lx_schedule_task(void *ctx, const char *job_id, const char *when_spec, const char *cmd) {
    (void)ctx;
    const RosieOsServices *os = rosie_os_services();
    return os && os->schedule_add && os->schedule_add(job_id, when_spec, cmd);
}

static bool lx_scroll_until(void *ctx, const char *query, int32_t wheel_dy, uint32_t max_steps,
                            RosieScrollUntilResult *res_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !query || !*query || !res_out) return false;
    int32_t lw = 1920, lh = 1080;
    pthread_mutex_lock(&la->perception_mu);
    if (la->last_w > 0) lw = la->last_w;
    if (la->last_h > 0) lh = la->last_h;
    pthread_mutex_unlock(&la->perception_mu);
    pthread_mutex_lock(&la->toolbelt_mu);
    ensure_toolbelt_init_locked(la);
    *res_out = rosie_cu_tool_scroll_until(&la->toolbelt, query, lw / 2, lh / 2, wheel_dy, max_steps);
    pthread_mutex_unlock(&la->toolbelt_mu);
    return true;
}

static bool lx_hover_probe(void *ctx, const char *app_id, int32_t x, int32_t y,
                           RosieHoverProbeResult *res_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !res_out) return false;
    pthread_mutex_lock(&la->toolbelt_mu);
    ensure_toolbelt_init_locked(la);
    *res_out = rosie_cu_tool_hover_probe(&la->toolbelt, app_id ? app_id : "desktop", x, y, 420u);
    if (res_out->found && !res_out->from_atlas_cache && la->icon_atlas_path[0]) {
        (void)rosie_cu_atlas_save(&la->toolbelt.icon_atlas, la->icon_atlas_path);
    }
    pthread_mutex_unlock(&la->toolbelt_mu);
    return true;
}

static bool lx_diff_after_action(void *ctx, RosieDiffResult *diff_out,
                                 char *new_text_out, size_t new_text_cap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !diff_out) return false;
    if (new_text_out && new_text_cap > 0) new_text_out[0] = '\0';
    pthread_mutex_lock(&la->toolbelt_mu);
    ensure_toolbelt_init_locked(la);
    *diff_out = rosie_cu_tool_diff_after_action(&la->toolbelt);
    pthread_mutex_unlock(&la->toolbelt_mu);
    if (diff_out->changed && diff_out->changed_bbox.w >= 20 && diff_out->changed_bbox.h >= 12 &&
        new_text_out && new_text_cap > 0) {
        uint8_t *snap_rgb = NULL;
        int32_t sw = 0, sh = 0;
        if (agent_copy_last_rgb(la, &snap_rgb, &sw, &sh, NULL, NULL) && snap_rgb) {
            RosieSceneGraph dsc;
            memset(&dsc, 0, sizeof(dsc));
            uint32_t dn = 0u;
            pthread_mutex_lock(&la->ocr_mu);
            ensure_ocr_init_locked(la);
            if (la->ocr && la->ocr_be && la->ocr_be->extract_roi) {
                dn = la->ocr_be->extract_roi(la->ocr, snap_rgb, sw, sh, sw * 3, diff_out->changed_bbox, &dsc);
            }
            pthread_mutex_unlock(&la->ocr_mu);
            free(snap_rgb);
            if (dn > 0u) {
                RosieStr s;
                rosie_str_init(&s, 160);
                uint32_t take = dsc.n_nodes < 5u ? dsc.n_nodes : 5u;
                for (uint32_t i = 0; i < take; i++) {
                    if (i > 0u) rosie_str_append(&s, " | ");
                    rosie_str_append(&s, dsc.nodes[i].label);
                }
                rosie_strlcpy(new_text_out, s.data ? s.data : "", new_text_cap);
                rosie_str_clear(&s);
            }
        }
    }
    return true;
}

static void write_agent_runtime_files(RosieLinuxAgent *la, const RosieAgentSnapshot *snap) {
    if (!la || !snap || !la->paths.agent_state || !la->paths.agent_status_json) return;
    agent_write_atomic_private(la->paths.agent_state, rosie_agent_state_name(snap->state));

    bool suppressed = agent_privacy_is_hushed_or_incognito(la);
    char red_goal[256] = "";
    char red_status[256] = "";
    char red_prompt[256] = "";
    char red_phase[128] = "";
    if (suppressed) {
        rosie_strlcpy(red_goal,   snap->goal[0] ? "[redacted]" : "", sizeof(red_goal));
        rosie_strlcpy(red_status, snap->status_line[0] ? "[redacted]" : "", sizeof(red_status));
        rosie_strlcpy(red_prompt, snap->prompt_text[0] ? "[redacted]" : "", sizeof(red_prompt));
        rosie_strlcpy(red_phase,  snap->phase_title[0] ? "[redacted]" : "", sizeof(red_phase));
    } else {
        agent_redact_snippet(snap->goal,        red_goal,   sizeof(red_goal));
        agent_redact_snippet(snap->status_line, red_status, sizeof(red_status));
        agent_redact_snippet(snap->prompt_text, red_prompt, sizeof(red_prompt));
        agent_redact_snippet(snap->phase_title, red_phase,  sizeof(red_phase));
    }

    RosieStr js;
    rosie_str_init(&js, 512);
    rosie_str_append_fmt(&js, "{\"state\":\"%s\",\"step\":%u,\"max_steps\":%u,\"channel\":\"",
                         rosie_agent_state_name(snap->state), snap->step, snap->max_steps);
    rosie_json_append_escaped(&js, snap->channel);
    rosie_str_append(&js, "\",\"app\":\"");
    rosie_json_append_escaped(&js, snap->active_app);
    rosie_str_append(&js, "\",\"goal\":\"");
    rosie_json_append_escaped(&js, red_goal);
    rosie_str_append(&js, "\",\"status\":\"");
    rosie_json_append_escaped(&js, red_status);
    rosie_str_append(&js, "\",\"prompt\":\"");
    rosie_json_append_escaped(&js, red_prompt);
    rosie_str_append_fmt(&js, "\",\"stats\":{\"wm\":%u,\"a11y\":%u,\"vision\":%u,\"shell\":%u,\"jit\":%u,\"tools\":%u,\"bridge\":%u,\"escalate\":%u,\"contracts\":%u,\"cycles\":%u,\"drifts\":%u,\"facts\":%u,\"phase\":%u,\"phases\":%u},\"phase_title\":\"",
                         snap->wm_hits, snap->a11y_hits, snap->vision_hits, snap->shell_hits,
                         snap->jit_hits, snap->tool_hits, snap->bridge_hits,
                         snap->escalate_hits, snap->contract_blocks,
                         snap->cycle_breaks, snap->drift_recoveries, snap->ledger_facts,
                         snap->phase_idx, snap->phase_total);
    rosie_json_append_escaped(&js, red_phase);
    rosie_str_append(&js, "\",\"trail\":[");
    for (uint32_t i = 0; i < snap->trail_count; i++) {
        if (i > 0u) rosie_str_append_char(&js, ',');
        char red_sum[160] = "";
        char red_out[160] = "";
        if (suppressed) {
            rosie_strlcpy(red_sum, "[redacted]", sizeof(red_sum));
            rosie_strlcpy(red_out, "[redacted]", sizeof(red_out));
        } else {
            agent_redact_snippet(snap->trail[i].summary, red_sum, sizeof(red_sum));
            agent_redact_snippet(snap->trail[i].outcome, red_out, sizeof(red_out));
        }
        rosie_str_append_fmt(&js, "{\"step\":%u,\"ch\":\"", snap->trail[i].step_num);
        rosie_json_append_escaped(&js, snap->trail[i].channel);
        rosie_str_append(&js, "\",\"sum\":\"");
        rosie_json_append_escaped(&js, red_sum);
        rosie_str_append(&js, "\",\"out\":\"");
        rosie_json_append_escaped(&js, red_out);
        rosie_str_append(&js, "\"}");
    }
    rosie_str_append(&js, "]}");
    agent_write_atomic_private(la->paths.agent_status_json, js.data ? js.data : "{}");
    rosie_str_clear(&js);
}

static gboolean dispatch_chat_snap_main(gpointer data) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)data;
    if (!la) return G_SOURCE_REMOVE;
    RosieChatSnapshot  snap;
    RosieLinuxChatUiCb cb = NULL;
    void              *ud = NULL;
    pthread_mutex_lock(&la->chat_mu);
    la->chat_snap_idle_id = 0u;
    if (!atomic_load(&la->shutting_down)) {
        cb = la->chat_cb;
        ud = la->chat_cb_ud;
        if (cb) rosie_chat_get_snapshot(&la->chat, &snap);
    }
    pthread_mutex_unlock(&la->chat_mu);
    if (cb) cb(&snap, ud);
    return G_SOURCE_REMOVE;
}

static void emit_chat_snapshot_locked(RosieLinuxAgent *la) {
    if (!la || !la->chat_cb || atomic_load(&la->shutting_down)) return;
    if (la->chat_snap_idle_id == 0u) {
        la->chat_snap_idle_id = g_idle_add_full(G_PRIORITY_DEFAULT, dispatch_chat_snap_main, la, NULL);
    }
}

static void *brain_unload_worker(void *arg) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)arg;
    if (!la || !la->brain) return NULL;
    if (pthread_mutex_trylock(&la->vram_slot_mu) == 0) {
        bool chat_live = false;
        pthread_mutex_lock(&la->chat_mu);
        chat_live = rosie_chat_is_active(&la->chat);
        pthread_mutex_unlock(&la->chat_mu);
        RosieAgentState st = rosie_linux_agent_get_state(la);
        if (!chat_live && st != ROSIE_AGENT_RUNNING && st != ROSIE_AGENT_WATCHING &&
            rosie_vision_specialist_is_loaded(la->brain)) {
            fprintf(stderr, "rosie-brain: idle timeout — unloading %s back to 0 MB VRAM\n",
                    rosie_vision_specialist_model_name(la->brain));
            fflush(stderr);
            rosie_vision_specialist_unload(la->brain);
        }
        pthread_mutex_unlock(&la->vram_slot_mu);
    }
    return NULL;
}

static gboolean brain_idle_unload_cb(gpointer data) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)data;
    if (!la) return G_SOURCE_REMOVE;
    la->brain_idle_timer = 0u;
    if (atomic_load(&la->shutting_down)) return G_SOURCE_REMOVE;
    bool chat_live = false;
    pthread_mutex_lock(&la->chat_mu);
    chat_live = rosie_chat_is_active(&la->chat);
    pthread_mutex_unlock(&la->chat_mu);
    RosieAgentState st = rosie_linux_agent_get_state(la);
    if (la->brain && !chat_live && st != ROSIE_AGENT_RUNNING && st != ROSIE_AGENT_WATCHING) {
        if (!agent_spawn_bg_thread(la, brain_unload_worker, la)) {
            schedule_brain_idle_main(la);
        }
    } else if (la->brain && rosie_vision_specialist_is_loaded(la->brain)) {
        schedule_brain_idle_main(la);
    }
    return G_SOURCE_REMOVE;
}

static gboolean schedule_brain_idle_main(gpointer data) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)data;
    if (!la) return G_SOURCE_REMOVE;
    pthread_mutex_lock(&la->ui_mu);
    la->brain_sched_idle_id = 0u;
    pthread_mutex_unlock(&la->ui_mu);
    if (atomic_load(&la->shutting_down)) return G_SOURCE_REMOVE;
    if (la->brain_idle_timer) {
        g_source_remove(la->brain_idle_timer);
        la->brain_idle_timer = 0u;
    }
    pthread_mutex_lock(&la->cfg_mu);
    guint secs = (la->cfg.agent_brain_idle_secs >= 15) ? (guint)la->cfg.agent_brain_idle_secs : 120u;
    pthread_mutex_unlock(&la->cfg_mu);
    la->brain_idle_timer = g_timeout_add_seconds(secs, brain_idle_unload_cb, la);
    return G_SOURCE_REMOVE;
}

static gboolean schedule_specialist_idle_main(gpointer data);

static void *specialist_unload_worker(void *arg) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)arg;
    if (!la || !la->specialist) return NULL;
    if (pthread_mutex_trylock(&la->vram_slot_mu) == 0) {
        RosieAgentState st = rosie_linux_agent_get_state(la);
        if (st != ROSIE_AGENT_RUNNING && st != ROSIE_AGENT_WATCHING) {
            rosie_vision_specialist_unload(la->specialist);
        }
        pthread_mutex_unlock(&la->vram_slot_mu);
    }
    return NULL;
}

static gboolean specialist_idle_unload_cb(gpointer data) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)data;
    if (!la) return G_SOURCE_REMOVE;
    la->specialist_idle_timer = 0u;
    if (atomic_load(&la->shutting_down)) return G_SOURCE_REMOVE;
    RosieAgentState st = rosie_linux_agent_get_state(la);
    if (la->specialist && st != ROSIE_AGENT_RUNNING && st != ROSIE_AGENT_WATCHING) {
        if (!agent_spawn_bg_thread(la, specialist_unload_worker, la)) {
            schedule_specialist_idle_main(la);
        }
    }
    return G_SOURCE_REMOVE;
}

static gboolean schedule_specialist_idle_main(gpointer data) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)data;
    if (!la || atomic_load(&la->shutting_down)) return G_SOURCE_REMOVE;
    if (la->specialist_idle_timer) {
        g_source_remove(la->specialist_idle_timer);
        la->specialist_idle_timer = 0u;
    }
    /* Keep vision specialist warm for 90s between back-to-back tasks (1.4s vs 16.5s cold reload!),
     * then auto-unload cleanly back to 0 MB VRAM! */
    la->specialist_idle_timer = g_timeout_add_seconds(90u, specialist_idle_unload_cb, la);
    return G_SOURCE_REMOVE;
}

static gboolean cancel_specialist_idle_main(gpointer data) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)data;
    if (la && la->specialist_idle_timer) {
        g_source_remove(la->specialist_idle_timer);
        la->specialist_idle_timer = 0u;
    }
    return G_SOURCE_REMOVE;
}

static gboolean spec_idle_ctrl_main(gpointer data) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)data;
    if (!la) return G_SOURCE_REMOVE;
    pthread_mutex_lock(&la->ui_mu);
    la->spec_sched_idle_id = 0u;
    bool arm = la->spec_sched_arm;
    pthread_mutex_unlock(&la->ui_mu);
    if (atomic_load(&la->shutting_down)) return G_SOURCE_REMOVE;
    return arm ? schedule_specialist_idle_main(la) : cancel_specialist_idle_main(la);
}

static void lx_on_snapshot(void *ctx, const RosieAgentSnapshot *snap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !snap || atomic_load(&la->shutting_down)) return;
    write_agent_runtime_files(la, snap);

    /* Keep specialist warm for 90s between consecutive tasks, then auto-unload to 0 MB VRAM! */
    if (la->specialist && !atomic_load(&la->shutting_down)) {
        if (snap->state == ROSIE_AGENT_DONE || snap->state == ROSIE_AGENT_STOPPED ||
            snap->state == ROSIE_AGENT_FAILED || snap->state == ROSIE_AGENT_IDLE) {
            agent_post_specialist_idle_ctrl(la, true);
        } else if (snap->state == ROSIE_AGENT_RUNNING) {
            agent_post_specialist_idle_ctrl(la, false);
        }
    }

    /* Native Real-Time Presence sync: arm/disarm 5 FPS zero-copy stream & human-priority yield! */
    {
        int64_t now_us = rosie_time_monotonic_us();
        bool is_live = (snap->state == ROSIE_AGENT_RUNNING || snap->state == ROSIE_AGENT_WATCHING);
        pthread_mutex_lock(&la->presence_mu);
        if (snap->click_seq != la->last_click_seq_seen) {
            la->last_click_seq_seen = snap->click_seq;
            if (snap->last_click_os_pointer) {
                rosie_yield_note_synthetic(&la->yield_guard, snap->last_click_x, snap->last_click_y, now_us);
            }
        }
        if (is_live && !la->stream_gate.session_active) {
            int32_t cx = -1, cy = -1;
            pthread_mutex_unlock(&la->presence_mu);
            (void)lx_get_cursor_pos(la, &cx, &cy);
            pthread_mutex_lock(&la->presence_mu);
            rosie_yield_arm(&la->yield_guard, cx, cy, now_us);
            rosie_stream_gate_set_session(&la->stream_gate, true);
        } else if (!is_live && la->stream_gate.session_active) {
            rosie_yield_disarm(&la->yield_guard);
            rosie_stream_gate_set_session(&la->stream_gate, false);
        }
        pthread_mutex_unlock(&la->presence_mu);
    }

    pthread_mutex_lock(&la->chat_mu);
    if (rosie_chat_is_active(&la->chat)) {
        if (snap->state == ROSIE_AGENT_DONE && snap->status_line[0]) {
            rosie_chat_record_task_result(&la->chat, snap->goal, snap->status_line);
            emit_chat_snapshot_locked(la);
        } else if (snap->state == ROSIE_AGENT_RUNNING || snap->state == ROSIE_AGENT_WATCHING) {
            rosie_chat_set_task_status(&la->chat, true,
                                       snap->status_line[0] ? snap->status_line : snap->goal);
            emit_chat_snapshot_locked(la);
        } else if (snap->state == ROSIE_AGENT_STOPPED || snap->state == ROSIE_AGENT_FAILED) {
            rosie_chat_set_task_status(&la->chat, false, snap->status_line);
            emit_chat_snapshot_locked(la);
        }
    } else if (snap->state == ROSIE_AGENT_DONE && snap->status_line[0] && la->chat.turn_count > 0u) {
        rosie_chat_record_task_result(&la->chat, snap->goal, snap->status_line);
    }
    pthread_mutex_unlock(&la->chat_mu);

    if (la->ui_cb && !atomic_load(&la->shutting_down)) {
        UiDispatchMsg *m = g_new0(UiDispatchMsg, 1);
        m->la = la;
        m->snap = *snap;
        pthread_mutex_lock(&la->ui_mu);
        if (!atomic_load(&la->shutting_down) && la->ui_idle_count < AGENT_MAX_UI_IDLES) {
            guint id = g_idle_add_full(G_PRIORITY_DEFAULT, dispatch_ui_snap_main, m, NULL);
            m->src_id = id;
            la->ui_idle_ids[la->ui_idle_count++] = id;
            m = NULL;
        }
        pthread_mutex_unlock(&la->ui_mu);
        if (m) g_free(m);
    }
}

/* ---------- Public API ---------- */

static void wf_join_all_slots(RosieLinuxAgent *la);

static void reload_owned_config(RosieLinuxAgent *la) {
    VoxConfig fresh;
    memset(&fresh, 0, sizeof(fresh));
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&fresh, cfg_path, NULL, NULL);

    VoxConfig old_cfg;
    pthread_mutex_lock(&la->cfg_mu);
    old_cfg = la->cfg;
    la->cfg = fresh;
    pthread_mutex_unlock(&la->cfg_mu);
    vox_config_clear(&old_cfg);
}

RosieLinuxAgent *rosie_linux_agent_new(const VoxConfig *cfg,
                                       const VoxPaths  *paths,
                                       RosieLinuxAgentUiCb on_ui_snap,
                                       void *userdata) {
    (void)paths;
    RosieLinuxAgent *la = (RosieLinuxAgent *)calloc(1u, sizeof(RosieLinuxAgent));
    if (!la) return NULL;
    pthread_mutex_init(&la->ui_mu, NULL);
    pthread_mutex_init(&la->perception_mu, NULL);
    pthread_mutex_init(&la->ocr_mu, NULL);
    pthread_mutex_init(&la->toolbelt_mu, NULL);
    pthread_mutex_init(&la->cfg_mu, NULL);
    pthread_mutex_init(&la->chat_mu, NULL);
    pthread_mutex_init(&la->chat_turn_mu, NULL);
    pthread_mutex_init(&la->vram_slot_mu, NULL);
    pthread_mutex_init(&la->wf_mu, NULL);
    pthread_mutex_init(&la->bg_mu, NULL);
    pthread_mutex_init(&la->identity_mu, NULL);
    pthread_mutex_init(&la->iot_mu, NULL);
    pthread_mutex_init(&la->user_mem_mu, NULL);
    pthread_mutex_init(&la->presence_mu, NULL);
    pthread_mutex_init(&la->stream_cap_mu, NULL);
    agent_vault_cache_init(&la->vault_cache);
    rosie_spk_vault_init(&la->spk_vault);
    atomic_store(&la->shutting_down, false);
    atomic_store(&la->bridge_matches_active, false);
    atomic_store_explicit(&la->chat_cancel_gen, 0u, memory_order_relaxed);
    rosie_wf_builder_init(&la->wf_builder);
    rosie_chat_init(&la->chat);
    rosie_cu_term_init(&la->term_trk);
    if (cfg) {
        vox_config_clone(&la->cfg, cfg);
    } else {
        reload_owned_config(la);
    }
    vox_paths_init(&la->paths);
    la->ui_cb = on_ui_snap;
    la->ui_userdata = userdata;
    rosie_yield_init(&la->yield_guard, 48);
    rosie_stream_gate_init(&la->stream_gate, ROSIE_STREAM_DEFAULT_FPS, false);
    atomic_store(&la->stream_stop, false);
    if (pthread_create(&la->stream_th, NULL, presence_stream_thread, la) == 0) {
        la->stream_alive = true;
    }

    rosie_bridges_init(&la->bridges);
    rosie_pty_mgr_init(&la->pty_mgr);
    rosie_mcp_hub_init(&la->mcp_hub);
    if (la->cfg.agent_bridge_enabled) {
        uint16_t bport = (la->cfg.agent_bridge_port > 0 && la->cfg.agent_bridge_port <= 65535)
                         ? (uint16_t)la->cfg.agent_bridge_port : ROSIE_CU_BRIDGE_DEFAULT_PORT;
        la->bridge = rosie_cu_bridge_start(bport);
        if (la->bridge) {
            (void)rosie_bridges_attach_ws_bridge(&la->bridges, la->bridge, "ws-bridge", ROSIE_BR_KIND_BROWSER, 50);
            fprintf(stderr, "rosie-agent: Universal Semantic UI Bridge listening on ws://127.0.0.1:%u\n",
                    (unsigned)rosie_cu_bridge_port(la->bridge));
        }
    }
    (void)rosie_pty_mgr_attach(&la->bridges, &la->pty_mgr, 70);
    {
        const char *home_mcp = g_get_home_dir();
        if (home_mcp && *home_mcp) {
            g_autofree char *mcp_cfg = g_build_filename(home_mcp, ".config", "rosie", "mcp.json", NULL);
            uint32_t loaded_mcp = rosie_mcp_hub_load_config(&la->mcp_hub, mcp_cfg, 2500);
            if (loaded_mcp > 0u) {
                fprintf(stderr, "rosie-agent: loaded %u MCP server(s) from %s\n", loaded_mcp, mcp_cfg);
            }
        }
        (void)rosie_mcp_hub_attach(&la->bridges, &la->mcp_hub, 90);
    }
    la->specialist = rosie_vision_specialist_new();
    if (la->specialist) {
        rosie_vision_specialist_configure(la->specialist, &la->cfg);
        rosie_vision_specialist_set_text_proposer(la->specialist, lx_propose_text_candidates, la);
        rosie_vision_specialist_set_text_anchors(la->specialist, lx_find_text_anchors, la);
#ifdef ROSIE_HAS_MTMD
        rosie_vision_specialist_set_geom_router(la->specialist, lx_route_geometry, la);
#endif
        if (la->cfg.agent_vision_model) {
            rosie_vision_specialist_select(la->specialist, la->cfg.agent_vision_model);
        }
    }
    pthread_mutex_init(&la->infer_mu, NULL);
    rosie_infer_router_init(&la->infer, NULL, NULL, NULL);
    (void)rosie_model_registry_load(&la->infer.reg, NULL);
    rosie_model_registry_sync_from_config(&la->infer.reg, &la->cfg);
    if (!rosie_fs_exists(la->infer.reg.file_path)) {
        (void)rosie_model_registry_save(&la->infer.reg, NULL);
    }

    la->brain = rosie_vision_specialist_new_for_role("brain", la->cfg.agent_brain_ctx, false);
    if (la->brain) {
        rosie_vision_specialist_configure_brain(la->brain, &la->cfg);
        if (la->cfg.agent_brain_model && la->cfg.agent_brain_model[0]) {
            rosie_vision_specialist_select(la->brain, la->cfg.agent_brain_model);
        }
        if (rosie_vision_specialist_available(la->brain)) {
            fprintf(stderr, "rosie-agent: dynamic brain slot armed (%s, vision=%s, idle=%ds)\n",
                    rosie_vision_specialist_model_name(la->brain),
                    rosie_vision_specialist_has_vision(la->brain) ? "on" : "off",
                    la->cfg.agent_brain_idle_secs);
            fflush(stderr);
        }
    }
    const char *home = g_get_home_dir();
    if (home && *home) {
        g_autofree char *rdir = g_build_filename(home, ".local", "share", "rosie", NULL);
        g_mkdir_with_parents(rdir, 0700);
        snprintf(la->uijit_path, sizeof(la->uijit_path), "%s/uijit.bin", rdir);
        snprintf(la->icon_atlas_path, sizeof(la->icon_atlas_path), "%s/icon_atlas.bin", rdir);
        snprintf(la->queue_path, sizeof(la->queue_path), "%s/task_queue.json", rdir);
        char mem_path[512];
        snprintf(mem_path, sizeof(mem_path), "%s/memory.jsonl", rdir);
        rosie_usermem_init(&la->user_mem, mem_path);
        (void)rosie_usermem_load(&la->user_mem);
    }
    {
        char *sdir = rosie_skills_default_dir();
        if (sdir) {
            rosie_strlcpy(la->skills_dir, sdir, sizeof(la->skills_dir));
            free(sdir);
        }
    }

    /* Milestone 64–67: Initialize live Identity, Biometric Vault path, AES-256-GCM Master Key,
     * Portable OS Actions, Scoped Chat Store, Dormant-Until-Configured IoT Hub, and ActionBus. */
    {
        g_autofree char *ddir = agent_default_data_dir();
        if (ddir && *ddir) {
            g_mkdir_with_parents(ddir, 0700);
            (void)chmod(ddir, 0700);
            /* Unified Shared SQLite Core (`rosie.sqlite`, Schema v2, WAL + synchronous=FULL) */
            char *db_path = rosie_db_default_path(ddir);
            if (db_path && rosie_db_open(&la->db, db_path)) {
                la->db_ready = true;
                rosie_db_set_shared(&la->db);
            }
            free(db_path);

            rosie_identity_init(&la->identity, ddir, true);
            snprintf(la->spk_vault_path, sizeof(la->spk_vault_path), "%s/speakers.json", ddir);
            if (la->db_ready && rosie_spkdb_load(&la->db, &la->spk_vault)) {
                la->spk_vault_mtime_us = rosie_fs_mtime_us(la->spk_vault_path);
            } else {
                int64_t spk_mt = rosie_fs_mtime_us(la->spk_vault_path);
                if (spk_mt > 0 && rosie_spk_vault_load(&la->spk_vault, la->spk_vault_path)) {
                    la->spk_vault_mtime_us = spk_mt;
                }
            }
            const RosieSpeakerProfile *init_own = rosie_spk_vault_find_owner(&la->spk_vault, NULL);
            rosie_strlcpy(la->identity.session_owner,
                          (init_own && init_own->name[0]) ? init_own->name : "You",
                          sizeof(la->identity.session_owner));
            la->identity.session_owner_role = ROSIE_ROLE_OWNER;
            rosie_strlcpy(la->identity.last_turn_speaker, la->identity.session_owner,
                          sizeof(la->identity.last_turn_speaker));
            la->identity.last_turn_role     = ROSIE_ROLE_OWNER;
            la->identity.last_turn_ms       = rosie_time_monotonic_us() / 1000LL;
            rosie_os_actions_init(&la->os_actions, NULL, NULL);
            rosie_os_ctrl_init(&la->os_ctrl, NULL, NULL);

            if (la->db_ready) {
                /* One-time idempotent lossless migration of legacy flat-file stores into rosie.sqlite */
                RosieAuthzCtx mig_az;
                rosie_authz_ctx_init(&mig_az, la->identity.session_owner, ROSIE_ROLE_OWNER, ddir);
                char *mvdir_init = rosie_meeting_vault_dir(&la->cfg);
                char *mem_init   = rosie_fs_join(ddir, "memory.jsonl");
                char *wfs_init   = rosie_wf_state_default_dir();
                (void)rosie_db_migrate_legacy_all(&la->db, &mig_az, ddir, mvdir_init,
                                                  la->spk_vault_path, la->paths.disk_history_file,
                                                  mem_init, wfs_init);
                free(mvdir_init);
                free(mem_init);
                free(wfs_init);
                if (la->spk_vault.count == 0u) (void)rosie_spkdb_load(&la->db, &la->spk_vault);
            }

            (void)rosie_chat_store_init(&la->chat_store, ddir,
                                        la->db_ready ? rosie_store_sqlite_ops() : NULL,
                                        la->db_ready ? (void *)&la->db : NULL);
            if (rosie_chat_store_load_or_create_key(ddir, la->enc_key) == 0) {
                la->has_enc_key = true;
                rosie_chat_store_set_enc_key(&la->chat_store, la->enc_key);
            }
            if ((la->db_ready && rosie_vault_store_open_shared(&la->vault_store, ddir, &la->db)) ||
                (!la->db_ready && rosie_vault_store_open(&la->vault_store, ddir, NULL))) {
                la->vault_store_ready = true;
                if (la->has_enc_key) rosie_vault_store_set_enc_key(&la->vault_store, la->enc_key);
                rosie_vault_store_set_encrypt_default(&la->vault_store, la->cfg.vault_encrypt_default);
                rosie_embedder_spectral_init(&la->embedder);
                rosie_vault_store_set_embedder(&la->vault_store, &la->embedder);
                rosie_vault_store_set_context_summarizer(&la->vault_store,
                                                         rosie_vault_default_context_prefix, NULL);
                RosieAuthzCtx init_az;
                rosie_authz_ctx_init(&init_az, la->identity.session_owner, ROSIE_ROLE_OWNER, ddir);
                (void)rosie_vault_reconcile(&la->vault_store, &init_az, NULL);
                (void)rosie_vault_drain_jobs(&la->vault_store, &init_az, 64u);
            }
            agent_iot_load_if_configured(&la->iot_hub, &la->iot_rt);
            if (la->db_ready) {
                if (la->iot_hub.count > 0u) (void)rosie_iotdb_save(&la->db, &la->iot_hub);
                else (void)rosie_iotdb_load(&la->db, &la->iot_hub);
            }
            rosie_action_bus_init(&la->action_bus);
            la->action_bus.os_actions    = &la->os_actions;
            la->action_bus.os_ctrl       = &la->os_ctrl;
            la->action_bus.chat_store    = &la->chat_store;
            la->action_bus.vault_enc_key = la->has_enc_key ? la->enc_key : NULL;
            la->action_bus.iot           = &la->iot_hub;
            la->action_bus.bridges       = &la->bridges;
            snprintf(la->action_bus.audit_path, sizeof(la->action_bus.audit_path),
                     "%s/audit.jsonl", ddir);
            rosie_strlcpy(la->os_actions.audit_path, la->action_bus.audit_path,
                          sizeof(la->os_actions.audit_path));
            rosie_strlcpy(la->os_ctrl.audit_path, la->action_bus.audit_path,
                          sizeof(la->os_ctrl.audit_path));
            la->bus_ready = true;
            /* Sync persisted [privacy] settings onto live identity FSM on startup. */
            la->privacy_auto_hush_enabled  = la->cfg.privacy_auto_hush;
            la->privacy_cfg_incognito_last = la->cfg.privacy_incognito;
            rosie_privacy_set_incognito(&la->identity.privacy, la->cfg.privacy_incognito);
            la->identity.idle_lock_ms = (la->cfg.privacy_idle_lock_min > 0)
                ? (int64_t)la->cfg.privacy_idle_lock_min * 60000LL
                : 0LL;
            if (la->cfg.privacy_quiet_hours) {
                int qs = la->cfg.privacy_quiet_start_hour;
                int qe = la->cfg.privacy_quiet_end_hour;
                if (qs < 0) qs = 0;
                if (qs > 23) qs = 23;
                if (qe < 0) qe = 0;
                if (qe > 23) qe = 23;
                la->identity.privacy.quiet_start_hour = qs;
                la->identity.privacy.quiet_end_hour   = qe;
            } else {
                la->identity.privacy.quiet_start_hour = 0;
                la->identity.privacy.quiet_end_hour   = 0;
            }
        }
    }

    RosieAgentHost host = {
        .name               = "linux-hyprland-atspi-vulkan-toolbelt-uijit",
        .list_windows       = lx_list_windows,
        .switch_workspace   = lx_switch_workspace,
        .focus_window       = lx_focus_window,
        .open_app           = lx_open_app,
        .open_url           = lx_open_url,
        .read_clipboard     = lx_read_clipboard,
        .run_shell          = lx_run_shell,
        .capture_scene      = lx_capture_scene,
        .visual_ground      = lx_visual_ground,
        .verify_visual_click = lx_verify_visual_click,
        .look_screen        = lx_look_screen,
        .get_cursor_pos     = lx_get_cursor_pos,
        .input              = rosie_cu_input_backend(),
        .decide_next        = lx_decide_next,
        .notify_user        = lx_notify_user,
        .on_snapshot        = lx_on_snapshot,
        .sleep_ms           = NULL,
        .read_terminal      = lx_read_terminal,
        .ocr_scene          = lx_ocr_scene,
        .watch_until_calm   = lx_watch_until_calm,
        .inhibit_sleep      = lx_inhibit_sleep,
        .schedule_task      = lx_schedule_task,
        .scroll_until       = lx_scroll_until,
        .hover_probe        = lx_hover_probe,
        .diff_after_action  = lx_diff_after_action,
        .uijit_path         = (la->cfg.agent_uijit_enabled && la->uijit_path[0]) ? la->uijit_path : NULL,
        .skills_dir         = la->skills_dir[0] ? la->skills_dir : NULL,
        .queue_path         = la->queue_path[0] ? la->queue_path : NULL,
        .task_auto_split    = la->cfg.agent_task_auto_split,
        .task_checkpoint_mode = la->cfg.agent_task_checkpoints,
        .bridge_available   = lx_bridge_available,
        .bridge_click       = lx_bridge_click,
        .bridge_type        = lx_bridge_type,
        .bridge_scroll      = lx_bridge_scroll,
        .bridge_navigate    = lx_bridge_navigate,
        .bridge_switch_tab  = lx_bridge_switch_tab,
        .bridge_new_tab     = lx_bridge_new_tab,
        .bridge_close_tab   = lx_bridge_close_tab,
        .bridge_read        = lx_bridge_read,
        .bridge_back        = lx_bridge_back,
        .bridge_wait_text   = lx_bridge_wait_text,
        .decide_escalate    = lx_decide_escalate,
        .bridges            = &la->bridges,
        .a11y_invoke        = lx_a11y_invoke,
        .a11y_set_text      = lx_a11y_set_text,
        .show_guide         = lx_show_guide,
        .poll_user_takeover     = lx_poll_user_takeover,
        .set_llm_busy           = lx_set_llm_busy,
        .note_synthetic_pointer = lx_note_synthetic_pointer,
        .user_memory        = NULL,
        .format_user_memory = lx_format_user_memory,
    };
    la->agent = rosie_agent_new(&host, la);
    if (!la->agent) {
        rosie_linux_agent_free(la);
        return NULL;
    }

    RosieAgentSnapshot empty;
    memset(&empty, 0, sizeof(empty));
    empty.state = ROSIE_AGENT_IDLE;
    write_agent_runtime_files(la, &empty);
    /* Clear any stale chat_state file left over from a previous daemon run/crash so
     * normal dictations on boot are NEVER hijacked by a phantom inactive chat! */
    if (la->paths.chat_state) unlink(la->paths.chat_state);
    return la;
}

void rosie_linux_agent_free(RosieLinuxAgent *la) {
    if (!la) return;
    atomic_store(&la->shutting_down, true);
    atomic_store(&la->stop_watch, true);
    (void)rosie_linux_agent_stop_workflow(la, NULL);

    if (la->paths.chat_state) unlink(la->paths.chat_state);
    if (la->stream_alive) {
        atomic_store(&la->stream_stop, true);
        pthread_join(la->stream_th, NULL);
        la->stream_alive = false;
    }
    if (la->agent) {
        rosie_agent_free(la->agent);
        la->agent = NULL;
    }
    /* Join ALL tracked workflow runner and background worker threads before tearing down subsystems! */
    wf_join_all_slots(la);
    agent_join_all_bg_threads(la);

    /* Remove any pending GTK idle/timeout sources now that no worker threads can schedule more. */
    pthread_mutex_lock(&la->ui_mu);
    for (size_t i = 0u; i < la->ui_idle_count; i++) {
        if (la->ui_idle_ids[i]) g_source_remove(la->ui_idle_ids[i]);
    }
    la->ui_idle_count = 0u;
    if (la->brain_sched_idle_id) {
        g_source_remove(la->brain_sched_idle_id);
        la->brain_sched_idle_id = 0u;
    }
    if (la->spec_sched_idle_id) {
        g_source_remove(la->spec_sched_idle_id);
        la->spec_sched_idle_id = 0u;
    }
    pthread_mutex_unlock(&la->ui_mu);

    if (la->brain_idle_timer) {
        g_source_remove(la->brain_idle_timer);
        la->brain_idle_timer = 0u;
    }
    if (la->specialist_idle_timer) {
        g_source_remove(la->specialist_idle_timer);
        la->specialist_idle_timer = 0u;
    }
    pthread_mutex_lock(&la->chat_mu);
    if (la->chat_snap_idle_id) {
        g_source_remove(la->chat_snap_idle_id);
        la->chat_snap_idle_id = 0u;
    }
    la->chat_cb = NULL;
    pthread_mutex_unlock(&la->chat_mu);

    if (la->bridge) {
        rosie_cu_bridge_stop(la->bridge);
        la->bridge = NULL;
    }
    rosie_mcp_hub_shutdown(&la->mcp_hub);
    rosie_pty_mgr_shutdown(&la->pty_mgr);
    if (la->tiles_inited) {
        rosie_cu_tiles_free(&la->tiles);
        la->tiles_inited = false;
    }
    if (la->retina && la->retina_be && la->retina_be->destroy) {
        la->retina_be->destroy(la->retina);
        la->retina = NULL;
    }
    pthread_mutex_lock(&la->stream_cap_mu);
    if (la->universal_cap) {
        rosie_linux_capture_destroy(la->universal_cap);
        la->universal_cap = NULL;
    }
    if (la->game_input) {
        rosie_linux_game_input_free(la->game_input);
        la->game_input = NULL;
    }
    if (la->vdisplay) {
        rosie_linux_vdisplay_destroy(la->vdisplay);
        la->vdisplay = NULL;
    }
    pthread_mutex_unlock(&la->stream_cap_mu);
    pthread_mutex_destroy(&la->stream_cap_mu);
    if (la->ocr && la->ocr_be && la->ocr_be->destroy) {
        la->ocr_be->destroy(la->ocr);
        la->ocr = NULL;
    }
    if (la->brain) {
        rosie_vision_specialist_free(la->brain);
        la->brain = NULL;
    }
    if (la->specialist) {
        rosie_vision_specialist_free(la->specialist);
        la->specialist = NULL;
    }
    pthread_mutex_lock(&la->infer_mu);
    rosie_infer_router_clear(&la->infer);
    pthread_mutex_unlock(&la->infer_mu);
    pthread_mutex_destroy(&la->infer_mu);
    if (la->remote_cli) {
        rosie_remote_unref(la->remote_cli);
        la->remote_cli = NULL;
    }
    if (la->spk_enc) {
        rosie_spk_encoder_free(la->spk_enc);
        la->spk_enc = NULL;
    }
    rosie_spk_vault_clear(&la->spk_vault);
    if (la->vault_store_ready) {
        rosie_vault_store_close(&la->vault_store);
        la->vault_store_ready = false;
    }
    if (la->bus_ready) {
        rosie_chat_store_clear(&la->chat_store);
        la->bus_ready = false;
    }
    if (la->db_ready) {
        rosie_db_set_shared(NULL);
        rosie_db_close(&la->db);
        la->db_ready = false;
    }
    agent_iot_clear(&la->iot_rt);
    agent_vault_cache_clear(&la->vault_cache);
    rosie_secure_zero(la->enc_key, sizeof(la->enc_key));
    la->has_enc_key = false;

    lx_inhibit_sleep(la, false, NULL);
    free(la->tb_rgba);
    la->tb_rgba = NULL;
    free(la->prev_rgb);
    la->prev_rgb = NULL;
    free(la->last_rgb);
    la->last_rgb = NULL;
    vox_paths_clear(&la->paths);
    vox_config_clear(&la->cfg);
    pthread_mutex_destroy(&la->iot_mu);
    pthread_mutex_destroy(&la->identity_mu);
    pthread_mutex_destroy(&la->bg_mu);
    pthread_mutex_destroy(&la->user_mem_mu);
    pthread_mutex_destroy(&la->wf_mu);
    pthread_mutex_destroy(&la->vram_slot_mu);
    pthread_mutex_destroy(&la->chat_turn_mu);
    pthread_mutex_destroy(&la->chat_mu);
    pthread_mutex_destroy(&la->cfg_mu);
    pthread_mutex_destroy(&la->toolbelt_mu);
    pthread_mutex_destroy(&la->ocr_mu);
    pthread_mutex_destroy(&la->perception_mu);
    pthread_mutex_destroy(&la->ui_mu);
    pthread_mutex_destroy(&la->presence_mu);
    free(la);
}

void rosie_linux_agent_set_remote(RosieLinuxAgent *la, RosieRemoteClient *remote_cli) {
    if (!la) return;
    RosieRemoteClient *new_ref = remote_cli ? rosie_remote_ref(remote_cli) : NULL;
    pthread_mutex_lock(&la->cfg_mu);
    RosieRemoteClient *old_ref = la->remote_cli;
    la->remote_cli = new_ref;
    pthread_mutex_unlock(&la->cfg_mu);
    if (old_ref) rosie_remote_unref(old_ref);
}

typedef struct {
    RosieLinuxAgent *la;
    VoxConfig        cfg;
    char             vmod[128];
    char             bmod[256];
} AgentConfigSyncJob;

static void *agent_config_sync_worker(void *arg) {
    AgentConfigSyncJob *job = (AgentConfigSyncJob *)arg;
    if (!job) return NULL;
    if (job->la && !atomic_load(&job->la->shutting_down)) {
        pthread_mutex_lock(&job->la->vram_slot_mu);
        if (job->la->specialist) {
            rosie_vision_specialist_configure(job->la->specialist, &job->cfg);
            rosie_vision_specialist_select(job->la->specialist, job->vmod);
        }
        if (job->la->brain) {
            rosie_vision_specialist_configure_brain(job->la->brain, &job->cfg);
            rosie_vision_specialist_select(job->la->brain, job->bmod);
        }
        pthread_mutex_unlock(&job->la->vram_slot_mu);
    }
    vox_config_clear(&job->cfg);
    free(job);
    return NULL;
}

void rosie_linux_agent_update_config(RosieLinuxAgent *la, const VoxConfig *cfg) {
    if (!la) return;
    if (cfg) {
        VoxConfig fresh;
        memset(&fresh, 0, sizeof(fresh));
        vox_config_clone(&fresh, cfg);
        VoxConfig old_cfg;
        pthread_mutex_lock(&la->cfg_mu);
        old_cfg = la->cfg;
        la->cfg = fresh;
        pthread_mutex_unlock(&la->cfg_mu);
        vox_config_clear(&old_cfg);
    } else {
        reload_owned_config(la);
    }

    AgentConfigSyncJob *job = (AgentConfigSyncJob *)calloc(1u, sizeof(AgentConfigSyncJob));
    if (!job) return;
    job->la = la;
    agent_clone_config(la, &job->cfg);

    /* Sync [privacy] config fields onto live identity FSM and hot-reload iot.json if changed. */
    if (la->vault_store_ready) {
        rosie_vault_store_set_encrypt_default(&la->vault_store, job->cfg.vault_encrypt_default);
    }
    pthread_mutex_lock(&la->identity_mu);
    la->privacy_auto_hush_enabled = job->cfg.privacy_auto_hush;
    if (la->bus_ready) {
        if (!job->cfg.privacy_auto_hush) {
            la->identity.privacy.auto_hushed    = false;
            la->identity.privacy.hush_reason[0] = '\0';
        }
        if (job->cfg.privacy_incognito != la->privacy_cfg_incognito_last) {
            rosie_privacy_set_incognito(&la->identity.privacy, job->cfg.privacy_incognito);
            if (job->cfg.privacy_incognito) la->active_chat_session_id[0] = '\0';
        }
        la->privacy_cfg_incognito_last = job->cfg.privacy_incognito;
        la->identity.idle_lock_ms = (job->cfg.privacy_idle_lock_min > 0)
            ? (int64_t)job->cfg.privacy_idle_lock_min * 60000LL
            : 0LL;
        if (job->cfg.privacy_quiet_hours) {
            int qs = job->cfg.privacy_quiet_start_hour;
            int qe = job->cfg.privacy_quiet_end_hour;
            if (qs < 0) qs = 0;
            if (qs > 23) qs = 23;
            if (qe < 0) qe = 0;
            if (qe > 23) qe = 23;
            la->identity.privacy.quiet_start_hour = qs;
            la->identity.privacy.quiet_end_hour   = qe;
        } else {
            la->identity.privacy.quiet_start_hour = 0;
            la->identity.privacy.quiet_end_hour   = 0;
        }
    }
    pthread_mutex_unlock(&la->identity_mu);

    pthread_mutex_lock(&la->iot_mu);
    if (la->bus_ready) {
        (void)agent_iot_reload_if_changed(&la->iot_hub, &la->iot_rt);
    }
    pthread_mutex_unlock(&la->iot_mu);

    rosie_strlcpy(job->vmod,
                  (job->cfg.agent_vision_model && job->cfg.agent_vision_model[0])
                      ? job->cfg.agent_vision_model : "auto",
                  sizeof(job->vmod));
    rosie_strlcpy(job->bmod,
                  (job->cfg.agent_brain_model && job->cfg.agent_brain_model[0])
                      ? job->cfg.agent_brain_model : "off",
                  sizeof(job->bmod));
    if (!agent_spawn_bg_thread(la, agent_config_sync_worker, job)) {
        vox_config_clear(&job->cfg);
        free(job);
    }
}

bool rosie_linux_agent_start(RosieLinuxAgent *la, const char *goal) {
    if (!la || !la->agent) return false;
    pthread_mutex_lock(&la->cfg_mu);
    bool enabled = la->cfg.agent_enabled;
    int max_s = la->cfg.agent_max_steps;
    bool ckpt = la->cfg.agent_task_checkpoints;
    pthread_mutex_unlock(&la->cfg_mu);
    if (!enabled) return false;
    atomic_store(&la->stop_watch, false);
    uint32_t cap = (max_s <= 0) ? ROSIE_AGENT_MAX_STEPS
                 : ((max_s >= 4 && max_s <= ROSIE_AGENT_MAX_STEPS) ? (uint32_t)max_s : 20u);
    return rosie_agent_start_managed(la->agent, goal, cap, false, ckpt);
}

bool rosie_linux_agent_start_managed(RosieLinuxAgent *la, const char *goal,
                                     bool force_split, bool checkpoint_mode) {
    if (!la || !la->agent) return false;
    pthread_mutex_lock(&la->cfg_mu);
    bool enabled = la->cfg.agent_enabled;
    int max_s = la->cfg.agent_max_steps;
    pthread_mutex_unlock(&la->cfg_mu);
    if (!enabled) return false;
    atomic_store(&la->stop_watch, false);
    uint32_t cap = (max_s <= 0) ? ROSIE_AGENT_MAX_STEPS
                 : ((max_s >= 4 && max_s <= ROSIE_AGENT_MAX_STEPS) ? (uint32_t)max_s : 20u);
    return rosie_agent_start_managed(la->agent, goal, cap, force_split, checkpoint_mode);
}

bool rosie_linux_agent_resume_queue(RosieLinuxAgent *la) {
    if (!la || !la->agent) return false;
    atomic_store(&la->stop_watch, false);
    return rosie_agent_resume_queue(la->agent);
}

bool rosie_linux_agent_skip_phase(RosieLinuxAgent *la) {
    return la && la->agent && rosie_agent_skip_phase(la->agent);
}

bool rosie_linux_agent_retry_phase(RosieLinuxAgent *la) {
    return la && la->agent && rosie_agent_retry_phase(la->agent);
}

bool rosie_linux_agent_add_subtask(RosieLinuxAgent *la, const char *title, const char *goal) {
    return la && la->agent && rosie_agent_add_subtask(la->agent, title, goal);
}

bool rosie_linux_agent_skill_save(RosieLinuxAgent *la, const char *hint) {
    if (!la || !la->agent) return false;
    pthread_mutex_lock(&la->cfg_mu);
    bool enabled = la->cfg.agent_enabled;
    pthread_mutex_unlock(&la->cfg_mu);
    if (!enabled) return false;
    atomic_store(&la->stop_watch, false);
    return rosie_agent_start_skill_save(la->agent, hint);
}

bool rosie_linux_agent_skill_refine(RosieLinuxAgent *la, const char *query) {
    if (!la || !la->agent) return false;
    pthread_mutex_lock(&la->cfg_mu);
    bool enabled = la->cfg.agent_enabled;
    pthread_mutex_unlock(&la->cfg_mu);
    if (!enabled) return false;
    atomic_store(&la->stop_watch, false);
    return rosie_agent_start_skill_refine(la->agent, query);
}

void rosie_linux_agent_stop(RosieLinuxAgent *la) {
    if (!la) return;
    atomic_store(&la->stop_watch, true);
    if (la->agent) rosie_agent_stop(la->agent);
}

void rosie_linux_agent_pause(RosieLinuxAgent *la) {
    if (la && la->agent) rosie_agent_pause(la->agent);
}

void rosie_linux_agent_resume(RosieLinuxAgent *la) {
    if (!la || !la->agent) return;
    int32_t cx = -1, cy = -1;
    (void)lx_get_cursor_pos(la, &cx, &cy);
    pthread_mutex_lock(&la->presence_mu);
    rosie_yield_arm(&la->yield_guard, cx, cy, rosie_time_monotonic_us());
    pthread_mutex_unlock(&la->presence_mu);
    rosie_agent_resume(la->agent);
}

bool rosie_linux_agent_approve(RosieLinuxAgent *la) {
    return la && la->agent && rosie_agent_approve(la->agent);
}

bool rosie_linux_agent_deny(RosieLinuxAgent *la) {
    return la && la->agent && rosie_agent_deny(la->agent);
}

bool rosie_linux_agent_reply(RosieLinuxAgent *la, const char *text) {
    return la && la->agent && rosie_agent_reply(la->agent, text);
}

bool rosie_linux_agent_steer(RosieLinuxAgent *la, const char *note) {
    if (!la || !la->agent || !note || !*note) return false;
    int32_t cx = -1, cy = -1;
    (void)lx_get_cursor_pos(la, &cx, &cy);
    pthread_mutex_lock(&la->presence_mu);
    rosie_yield_arm(&la->yield_guard, cx, cy, rosie_time_monotonic_us());
    pthread_mutex_unlock(&la->presence_mu);
    return rosie_agent_steer(la->agent, note);
}

bool rosie_linux_agent_look_cursor(RosieLinuxAgent *la, const char *question,
                                   char *answer_out, size_t answer_cap) {
    return la && la->agent && rosie_agent_look_cursor(la->agent, question, answer_out, answer_cap);
}

void rosie_linux_agent_get_snapshot(RosieLinuxAgent *la, RosieAgentSnapshot *out) {
    if (la && la->agent) rosie_agent_get_snapshot(la->agent, out);
}

RosieAgentState rosie_linux_agent_get_state(RosieLinuxAgent *la) {
    return (la && la->agent) ? rosie_agent_get_state(la->agent) : ROSIE_AGENT_IDLE;
}

void rosie_linux_agent_set_chat_cb(RosieLinuxAgent *la, RosieLinuxChatUiCb cb, void *userdata) {
    if (!la) return;
    pthread_mutex_lock(&la->chat_mu);
    la->chat_cb    = cb;
    la->chat_cb_ud = userdata;
    pthread_mutex_unlock(&la->chat_mu);
}

void rosie_linux_agent_set_stream_tts_cb(RosieLinuxAgent *la, RosieLinuxChatStreamTtsCb cb, void *userdata) {
    if (!la) return;
    pthread_mutex_lock(&la->chat_mu);
    la->chat_stream_tts_cb = cb;
    la->chat_stream_tts_ud = userdata;
    pthread_mutex_unlock(&la->chat_mu);
}

void rosie_linux_agent_set_capture_veil_cb(RosieLinuxAgent *la, RosieLinuxCaptureVeilCb cb, void *userdata) {
    if (!la) return;
    pthread_mutex_lock(&la->cfg_mu);
    la->capture_veil_cb = cb;
    la->capture_veil_ud = userdata;
    pthread_mutex_unlock(&la->cfg_mu);
}

typedef struct {
    RosieRemoteClient *cli;
    bool               is_start;
    char               lang[16];
} RemoteChatLifecycleJob;

static void *remote_chat_lifecycle_worker(void *arg) {
    RemoteChatLifecycleJob *job = (RemoteChatLifecycleJob *)arg;
    if (!job) return NULL;
    if (job->cli) {
        if (job->is_start) {
            (void)rosie_remote_chat_start(job->cli, job->lang[0] ? job->lang : NULL, 3000);
        } else {
            (void)rosie_remote_chat_end(job->cli, 2000);
        }
        rosie_remote_unref(job->cli);
    }
    free(job);
    return NULL;
}

void rosie_linux_agent_chat_start(RosieLinuxAgent *la, const char *lang) {
    if (!la) return;
    pthread_mutex_lock(&la->chat_mu);
    /* Preserve recent conversation memory across wakes / brief pauses (15 min rolling window)! */
    rosie_chat_resume_or_start(&la->chat, lang, 900u);
    emit_chat_snapshot_locked(la);
    pthread_mutex_unlock(&la->chat_mu);
    if (la->paths.chat_state) agent_write_atomic_private(la->paths.chat_state, "active");

    RosieRemoteClient *rcli = agent_ref_remote(la);
    if (rcli) {
        if (rosie_remote_get_caps(rcli) & VWP_CAP_CHAT) {
            RemoteChatLifecycleJob *job = (RemoteChatLifecycleJob *)calloc(1u, sizeof(RemoteChatLifecycleJob));
            if (job) {
                job->cli = rcli;
                job->is_start = true;
                if (lang && *lang) rosie_strlcpy(job->lang, lang, sizeof(job->lang));
                if (agent_spawn_bg_thread(la, remote_chat_lifecycle_worker, job)) {
                    rcli = NULL;
                } else {
                    free(job);
                }
            }
        }
        if (rcli) rosie_remote_unref(rcli);
    }
}

static bool agent_chat_turn_cancelled(const RosieLinuxAgent *la, uint64_t start_gen) {
    if (!la || atomic_load_explicit(&la->shutting_down, memory_order_acquire)) return true;
    if (start_gen == UINT64_MAX) return false;
    return atomic_load_explicit(&la->chat_cancel_gen, memory_order_acquire) != start_gen;
}

void rosie_linux_agent_cancel_chat(RosieLinuxAgent *la) {
    if (!la) return;
    atomic_fetch_add_explicit(&la->chat_cancel_gen, 1u, memory_order_acq_rel);
    RosieLinuxChatStreamTtsCb tcb = NULL;
    void                     *tud = NULL;
    pthread_mutex_lock(&la->chat_mu);
    la->chat.streaming_say[0] = '\0';
    tcb = la->chat_stream_tts_cb;
    tud = la->chat_stream_tts_ud;
    pthread_mutex_unlock(&la->chat_mu);
    if (tcb) tcb(NULL, tud);
}

void rosie_linux_agent_chat_end(RosieLinuxAgent *la) {
    if (!la) return;
    atomic_fetch_add_explicit(&la->chat_cancel_gen, 1u, memory_order_acq_rel);
    pthread_mutex_lock(&la->wf_mu);
    rosie_wf_builder_cancel(&la->wf_builder);
    pthread_mutex_unlock(&la->wf_mu);
    pthread_mutex_lock(&la->identity_mu);
    la->active_chat_session_id[0] = '\0';
    la->active_chat_session_owner[0] = '\0';
    pthread_mutex_unlock(&la->identity_mu);
    pthread_mutex_lock(&la->chat_mu);
    rosie_chat_end(&la->chat);
    emit_chat_snapshot_locked(la);
    pthread_mutex_unlock(&la->chat_mu);
    if (la->paths.chat_state) unlink(la->paths.chat_state);

    RosieRemoteClient *rcli = agent_ref_remote(la);
    if (rcli) {
        if (rosie_remote_get_caps(rcli) & VWP_CAP_CHAT) {
            RemoteChatLifecycleJob *job = (RemoteChatLifecycleJob *)calloc(1u, sizeof(RemoteChatLifecycleJob));
            if (job) {
                job->cli = rcli;
                job->is_start = false;
                if (agent_spawn_bg_thread(la, remote_chat_lifecycle_worker, job)) {
                    rcli = NULL;
                } else {
                    free(job);
                }
            }
        }
        if (rcli) rosie_remote_unref(rcli);
    }
}

/* ---------- Milestone 64–67: Live Identity, Biometrics & Privacy Lifecycle Hooks (C-06) ---------- */

void rosie_linux_agent_set_privacy_policy_cb(RosieLinuxAgent *la,
                                             RosieLinuxPrivacyPolicyCb cb,
                                             void *userdata) {
    if (!la) return;
    pthread_mutex_lock(&la->identity_mu);
    la->policy_cb    = cb;
    la->policy_cb_ud = userdata;
    pthread_mutex_unlock(&la->identity_mu);
}

bool rosie_linux_agent_get_last_turn_outcome(RosieLinuxAgent *la, RosieTurnOutcome *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!la) return false;
    pthread_mutex_lock(&la->identity_mu);
    bool has = la->has_last_outcome;
    if (has) *out = la->last_outcome;
    pthread_mutex_unlock(&la->identity_mu);
    return has;
}

void rosie_linux_agent_on_screen_lock(RosieLinuxAgent *la) {
    if (!la) return;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) rosie_identity_on_screen_lock(&la->identity);
    la->active_chat_session_id[0] = '\0';
    pthread_mutex_unlock(&la->identity_mu);
}

static void agent_emit_privacy_halo(RosieLinuxAgent *la) {
    if (!la) return;
    RosieTurnOutcome out;
    memset(&out, 0, sizeof(out));
    RosieLinuxPrivacyPolicyCb pol_cb = NULL;
    void                     *pol_ud = NULL;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) {
        RosieRole role = la->identity.session_owner[0]
            ? la->identity.session_owner_role
            : ROSIE_ROLE_SANDBOX;
        out.effective_role = role;
        out.tts_gain       = la->identity.privacy.locked ? 0.0f : 1.0f;
        out.tts_text_only  = la->identity.privacy.locked || la->identity.privacy.auto_hushed;
        out.halo           = rosie_privacy_get_halo(&la->identity.privacy, role, la->identity.tier2_active);
        pol_cb             = la->policy_cb;
        pol_ud             = la->policy_cb_ud;
    }
    pthread_mutex_unlock(&la->identity_mu);
    if (pol_cb) pol_cb(&out, pol_ud);
}

void rosie_linux_agent_panic_lock(RosieLinuxAgent *la) {
    if (!la) return;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) rosie_identity_panic_lock(&la->identity);
    la->active_chat_session_id[0] = '\0';
    pthread_mutex_unlock(&la->identity_mu);
    agent_emit_privacy_halo(la);
    rosie_linux_agent_stop(la);
    (void)rosie_linux_agent_stop_workflow(la, NULL);
}

static void agent_reload_spk_vault_locked(RosieLinuxAgent *la);

void rosie_linux_agent_unlock_clear(RosieLinuxAgent *la) {
    if (!la) return;
    int64_t now_ms = rosie_time_monotonic_us() / 1000LL;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) {
        la->identity.privacy.locked = false;
        if (!la->identity.session_owner[0]) {
            agent_reload_spk_vault_locked(la);
            const RosieSpeakerProfile *uown = rosie_spk_vault_find_owner(&la->spk_vault, NULL);
            rosie_strlcpy(la->identity.session_owner,
                          (uown && uown->name[0]) ? uown->name : "You",
                          sizeof(la->identity.session_owner));
            la->identity.session_owner_role = ROSIE_ROLE_OWNER;
        }
        la->identity.last_turn_ms = now_ms;
    }
    pthread_mutex_unlock(&la->identity_mu);
    agent_emit_privacy_halo(la);
}

void rosie_linux_agent_set_incognito(RosieLinuxAgent *la, bool on) {
    if (!la) return;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) rosie_privacy_set_incognito(&la->identity.privacy, on);
    if (on) la->active_chat_session_id[0] = '\0';
    pthread_mutex_unlock(&la->identity_mu);
    agent_emit_privacy_halo(la);
}

bool rosie_linux_agent_is_incognito(RosieLinuxAgent *la) {
    if (!la) return false;
    bool on = false;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) on = la->identity.privacy.incognito;
    pthread_mutex_unlock(&la->identity_mu);
    return on;
}

bool rosie_linux_agent_is_locked(RosieLinuxAgent *la) {
    if (!la) return false;
    bool locked = false;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) locked = la->identity.privacy.locked;
    pthread_mutex_unlock(&la->identity_mu);
    return locked;
}

bool rosie_linux_agent_list_workflows(RosieLinuxAgent *la, char *out, size_t cap) {
    (void)la;
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    char *dir = rosie_workflow_default_dir();
    if (!dir) return false;
    RosieWorkflowStore *store = (RosieWorkflowStore *)calloc(1u, sizeof(RosieWorkflowStore));
    if (!store) {
        free(dir);
        return false;
    }
    uint32_t n = rosie_workflow_load_dir(store, dir);
    free(dir);
    if (n == 0u) {
        free(store);
        rosie_strlcpy(out, "No saved workflows yet.", cap);
        return false;
    }
    RosieStr sb;
    rosie_str_init(&sb, 512u);
    rosie_str_append_fmt(&sb, "%u workflow%s: ", n, (n == 1u) ? "" : "s");
    for (uint32_t i = 0u; i < n && i < 12u; i++) {
        const RosieWorkflow *wf = &store->items[i];
        const char *label = wf->name[0] ? wf->name : wf->slug;
        rosie_str_append_fmt(&sb, "%s%s%s",
                             (i > 0u) ? ", " : "",
                             label,
                             wf->enabled ? "" : " (off)");
    }
    if (n > 12u) {
        rosie_str_append_fmt(&sb, " (+%u more)", n - 12u);
    }
    rosie_strlcpy(out, sb.data ? sb.data : "", cap);
    rosie_str_clear(&sb);
    free(store);
    return true;
}

void rosie_linux_agent_set_meeting_active(RosieLinuxAgent *la, bool active) {
    if (!la) return;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) rosie_identity_set_meeting_active(&la->identity, active);
    pthread_mutex_unlock(&la->identity_mu);
}

void rosie_linux_agent_set_playback_active(RosieLinuxAgent *la, bool active) {
    if (!la) return;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) rosie_identity_set_playback_active(&la->identity, active);
    pthread_mutex_unlock(&la->identity_mu);
}

void rosie_linux_agent_revoke(RosieLinuxAgent *la, const char *identity_name) {
    if (!la || !identity_name || !*identity_name) return;
    pthread_mutex_lock(&la->identity_mu);
    if (la->bus_ready) rosie_identity_revoke(&la->identity, identity_name);
    if (rosie_str_ieq(la->active_chat_session_owner, identity_name)) {
        la->active_chat_session_id[0] = '\0';
        la->active_chat_session_owner[0] = '\0';
    }
    pthread_mutex_unlock(&la->identity_mu);
}

bool rosie_linux_agent_start_tier2_challenge(RosieLinuxAgent *la,
                                             const char      *action_desc,
                                             char             code_out[8]) {
    if (!la || !code_out) return false;
    code_out[0] = '\0';
    int64_t now_ms = rosie_time_monotonic_us() / 1000LL;
    pthread_mutex_lock(&la->identity_mu);
    bool ok = la->bus_ready &&
              rosie_identity_start_tier2_challenge(&la->identity, action_desc, now_ms, code_out);
    pthread_mutex_unlock(&la->identity_mu);
    return ok;
}

bool rosie_linux_agent_verify_tier2_challenge(RosieLinuxAgent *la,
                                              const char      *spoken_or_typed,
                                              const char      *speaker_name_opt,
                                              bool             physical_or_mobile_confirm) {
    if (!la) return false;
    int64_t now_ms = rosie_time_monotonic_us() / 1000LL;
    pthread_mutex_lock(&la->identity_mu);
    bool ok = la->bus_ready &&
              rosie_identity_verify_tier2_challenge(&la->identity, spoken_or_typed,
                                                    speaker_name_opt,
                                                    physical_or_mobile_confirm, now_ms);
    pthread_mutex_unlock(&la->identity_mu);
    return ok;
}

bool rosie_linux_agent_is_chatting(RosieLinuxAgent *la) {
    if (!la) return false;
    pthread_mutex_lock(&la->chat_mu);
    bool act = rosie_chat_is_active(&la->chat);
    pthread_mutex_unlock(&la->chat_mu);
    return act;
}

bool rosie_linux_agent_expire_stale_chat(RosieLinuxAgent *la, uint32_t idle_timeout_secs) {
    if (!la) return false;
    pthread_mutex_lock(&la->chat_mu);
    bool stale = rosie_chat_is_stale(&la->chat, rosie_time_monotonic_us(), idle_timeout_secs);
    pthread_mutex_unlock(&la->chat_mu);
    if (!stale) return false;
    rosie_linux_agent_chat_end(la);
    return true;
}

void rosie_linux_agent_chat_set_phase(RosieLinuxAgent *la, RosieChatPhase phase) {
    if (!la) return;
    pthread_mutex_lock(&la->chat_mu);
    rosie_chat_set_phase(&la->chat, phase);
    emit_chat_snapshot_locked(la);
    pthread_mutex_unlock(&la->chat_mu);
}

void rosie_linux_agent_chat_get_snapshot(RosieLinuxAgent *la, RosieChatSnapshot *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!la) return;
    pthread_mutex_lock(&la->chat_mu);
    rosie_chat_get_snapshot(&la->chat, out);
    pthread_mutex_unlock(&la->chat_mu);
}

void rosie_linux_agent_chat_record_greeting(RosieLinuxAgent *la, const char *greeting) {
    if (!la || !greeting || !*greeting) return;
    pthread_mutex_lock(&la->chat_mu);
    rosie_chat_append(&la->chat, ROSIE_CHAT_ROLE_ASSISTANT, greeting);
    rosie_chat_set_phase(&la->chat, ROSIE_CHAT_PHASE_SPEAKING);
    emit_chat_snapshot_locked(la);
    pthread_mutex_unlock(&la->chat_mu);
}

/* Gather live desktop context for Voice Chat (~0-15ms, 0 LLM cost) via portable core formatter.
 * Minimal by default (1-line active window only) so background workspace tabs never bait casual
 * conversation into launching unrequested tasks; expands open windows/tabs ONLY when the user's
 * utterance actually references windows, tabs, or workspaces! */
static bool utterance_mentions_windows_or_tabs(const char *utterance) {
    if (!utterance || !*utterance) return false;
    char *low = rosie_utf8_tolower(utterance);
    if (!low) return false;
    bool m = (strstr(low, "tab") != NULL || strstr(low, "window") != NULL ||
              strstr(low, "workspace") != NULL || strstr(low, "open ") != NULL ||
              strstr(low, "switch") != NULL || strstr(low, "close") != NULL ||
              strstr(low, "sekme") != NULL || strstr(low, "pencere") != NULL ||
              strstr(low, "açık") != NULL || strstr(low, "geç") != NULL);
    free(low);
    return m;
}

static void build_chat_desktop_context(RosieLinuxAgent *la, const char *utterance, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!la) return;

    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    if (rosie_privacy_is_sensitive_window(wctx.app_class, wctx.title, NULL, 0u)) {
        vox_compositor_clear(&wctx);
        return;
    }
    bool want_full = utterance_mentions_windows_or_tabs(utterance);

    char win_list[512] = "";
    RosieSceneGraph *bscene = NULL;
    if (want_full) {
        (void)lx_list_windows(la, win_list, sizeof(win_list));
        bool is_browser = rosie_cu_app_is_browser(wctx.app_class);
        if (is_browser && la->bridge && rosie_cu_bridge_connected(la->bridge)) {
            bscene = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
            if (bscene && (!rosie_cu_bridge_observe(la->bridge, bscene, 250) ||
                           agent_url_is_sensitive(bscene->url))) {
                free(bscene);
                bscene = NULL;
            }
        }
    }

    (void)rosie_cu_format_desktop_context(wctx.app_class, wctx.title,
                                          win_list[0] ? win_list : NULL,
                                          bscene, out, cap);
    free(bscene);
    vox_compositor_clear(&wctx);
}

/* Instant 0-step Chat micro-tools (<30ms, zero agent spinup). Returns true if handled. */
static bool execute_chat_micro_tool(RosieLinuxAgent *la, const char *tool, const char *lang,
                                    char *say_io, size_t say_cap) {
    if (!la || !tool || !*tool) return false;
    bool tr = (lang && strncmp(lang, "tr", 2) == 0);

    if (rosie_str_ieq(tool, "time")) {
        time_t now = time(NULL);
        struct tm lt;
        localtime_r(&now, &lt);
        if (tr) {
            snprintf(say_io, say_cap, "Saat %02d:%02d, tarih %02d.%02d.%04d.",
                     lt.tm_hour, lt.tm_min, lt.tm_mday, lt.tm_mon + 1, lt.tm_year + 1900);
        } else {
            char tbuf[64] = "";
            strftime(tbuf, sizeof(tbuf), "%I:%M %p on %A, %B %d", &lt);
            snprintf(say_io, say_cap, "It's %s.", tbuf);
        }
        return true;
    }
    if (rosie_str_ieq(tool, "media_toggle") || rosie_str_ieq(tool, "media_next") ||
        rosie_str_ieq(tool, "media_prev")) {
        const char *sub = rosie_str_ieq(tool, "media_next") ? "next"
                        : rosie_str_ieq(tool, "media_prev") ? "previous" : "play-pause";
        const char *argv[] = { "playerctl", sub, NULL };
        int rc = -1;
        g_autofree char *out = spawn_capture_stdout(argv, &rc);
        (void)out;
        if (rc == 0 && !say_io[0]) {
            rosie_strlcpy(say_io, tr ? "Tamam." : "Done.", say_cap);
        }
        return rc == 0;
    }
    if (rosie_str_ieq(tool, "clipboard_read")) {
        char clip[240] = "";
        if (lx_read_clipboard(la, clip, sizeof(clip)) && clip[0]) {
            if (tr) snprintf(say_io, say_cap, "Panoda şu var: %.190s", clip);
            else    snprintf(say_io, say_cap, "Your clipboard has: %.190s", clip);
        } else {
            rosie_strlcpy(say_io, tr ? "Panon şu an boş." : "Your clipboard is currently empty.", say_cap);
        }
        return true;
    }
    return false;
}

typedef struct {
    RosieLinuxAgent        *la;
    uint64_t                cancel_gen;
    int64_t                 last_push_us;
    size_t                  spoken_len;
    bool                    suppress_tts;
    bool                    headless_remote;
    RosieLinuxRemoteDeltaCb remote_delta_cb;
    void                   *remote_delta_ud;
    char                    last_remote_say[1024];
    char                    spoken_prefix[1024];
} ChatStreamPushCtx;

static void on_chat_stream_partial(const char *partial_raw, void *ud) {
    ChatStreamPushCtx *sc = (ChatStreamPushCtx *)ud;
    if (!sc || !sc->la || !partial_raw || !*partial_raw) return;
    if (!sc->headless_remote && agent_chat_turn_cancelled(sc->la, sc->cancel_gen)) return;
    int64_t now = rosie_time_monotonic_us();
    if (sc->last_push_us > 0 && (now - sc->last_push_us) < 32000LL) return;

    char clean[1024] = "";
    if (!rosie_chat_extract_streaming_say(partial_raw, clean, sizeof(clean))) return;
    if (sc->headless_remote) {
        if (sc->remote_delta_cb && clean[0] && strcmp(clean, sc->last_remote_say) != 0) {
            sc->last_push_us = now;
            rosie_strlcpy(sc->last_remote_say, clean, sizeof(sc->last_remote_say));
            sc->remote_delta_cb(clean, sc->remote_delta_ud);
        }
        return;
    }
    if (agent_chat_turn_cancelled(sc->la, sc->cancel_gen)) return;

    sc->last_push_us = now;
    RosieLinuxChatStreamTtsCb tts_cb = NULL;
    void                     *tts_ud = NULL;
    pthread_mutex_lock(&sc->la->chat_mu);
    if (!agent_chat_turn_cancelled(sc->la, sc->cancel_gen)) {
        rosie_chat_set_streaming_preview(&sc->la->chat, clean);
        emit_chat_snapshot_locked(sc->la);
        if (!sc->suppress_tts) {
            tts_cb = sc->la->chat_stream_tts_cb;
            tts_ud = sc->la->chat_stream_tts_ud;
        }
    }
    pthread_mutex_unlock(&sc->la->chat_mu);

    /* Real-time sentence-streaming TTS: as soon as Sentence 1 finishes streaming (and intent is
     * safe to speak early, i.e. not "look" or "tool", and output policy allows speech), begin
     * neural synthesis immediately while the LLM is still streaming Sentences 2 & 3! */
    if (tts_cb && rosie_chat_stream_can_speak_early(partial_raw)) {
        char sent[384];
        size_t next_off = 0u;
        while (!agent_chat_turn_cancelled(sc->la, sc->cancel_gen) &&
               (next_off = rosie_chat_stream_pop_sentence(clean, sc->spoken_len, sent, sizeof(sent))) > 0u) {
            sc->spoken_len = next_off;
            size_t copy = (next_off < sizeof(sc->spoken_prefix) - 1u) ? next_off : (sizeof(sc->spoken_prefix) - 1u);
            memcpy(sc->spoken_prefix, clean, copy);
            sc->spoken_prefix[copy] = '\0';
            tts_cb(sent, tts_ud);
        }
    }
}

static bool wf_try_chat_preroute(RosieLinuxAgent *la, const char *user_utterance,
                                 const char *lang, RosieChatReply *reply_out);
static bool wf_handle_llm_op(RosieLinuxAgent *la, const char *workflow_op,
                             const char *lang, RosieChatReply *reply_out);

static void agent_reload_spk_vault_locked(RosieLinuxAgent *la) {
    if (!la || !la->spk_vault_path[0]) return;
    int64_t cur_mt = rosie_fs_mtime_us(la->spk_vault_path);
    if (cur_mt == la->spk_vault_mtime_us) return;
    if (cur_mt > 0) {
        RosieSpeakerVault fresh_v;
        rosie_spk_vault_init(&fresh_v);
        if (rosie_spk_vault_load(&fresh_v, la->spk_vault_path)) {
            rosie_spk_vault_clear(&la->spk_vault);
            la->spk_vault = fresh_v;
            la->spk_vault_mtime_us = cur_mt;
        } else {
            rosie_spk_vault_clear(&fresh_v);
        }
    } else {
        rosie_spk_vault_clear(&la->spk_vault);
        rosie_spk_vault_init(&la->spk_vault);
        la->spk_vault_mtime_us = 0;
    }
}

/* Build compact token-efficient ROSIE_SELF_STATE block injected into every chat turn prompt. */
static void agent_build_chat_self_ctx(RosieLinuxAgent *la,
                                      const RosieTurnOutcome *tout,
                                      const char *cur_lang,
                                      char *out,
                                      size_t out_cap) {
    if (!out || out_cap == 0u) return;
    out[0] = '\0';
    if (!la || !la->bus_ready || !tout) return;

    RosieStr sb;
    rosie_str_init(&sb, 512u);

    char spk_name[64]    = "You";
    char spk_voice[48]   = "";
    char spk_lang[16]    = "";
    char spk_prompt[512] = "";
    bool is_locked     = false;
    bool is_incognito  = false;
    bool is_hushed     = false;
    bool auto_hush_on  = true;
    int  qs_hour       = 0;
    int  qe_hour       = 0;
    int64_t idle_min   = 0;
    char profiles_line[256] = "";
    size_t prof_count = 0u;

    bool allow_prof_list = (tout->effective_role == ROSIE_ROLE_OWNER ||
                            tout->effective_role == ROSIE_ROLE_TRUSTED);

    pthread_mutex_lock(&la->identity_mu);
    agent_reload_spk_vault_locked(la);
    if (tout->turn_speaker[0]) {
        rosie_strlcpy(spk_name, tout->turn_speaker, sizeof(spk_name));
    } else if (la->identity.session_owner[0]) {
        rosie_strlcpy(spk_name, la->identity.session_owner, sizeof(spk_name));
    } else {
        rosie_strlcpy(spk_name, "Guest", sizeof(spk_name));
    }
    if (tout->tts_voice[0]) rosie_strlcpy(spk_voice, tout->tts_voice, sizeof(spk_voice));
    if (tout->preferred_lang[0]) rosie_strlcpy(spk_lang, tout->preferred_lang, sizeof(spk_lang));

    const RosieSpeakerProfile *cur_prof = rosie_spk_vault_find(&la->spk_vault, spk_name, NULL);
    if (!cur_prof && tout->effective_role == ROSIE_ROLE_OWNER) {
        cur_prof = rosie_spk_vault_find_owner(&la->spk_vault, NULL);
    }
    if (cur_prof) {
        if (cur_prof->name[0]) rosie_strlcpy(spk_name, cur_prof->name, sizeof(spk_name));
        if (!spk_voice[0] && cur_prof->tts_voice[0]) {
            rosie_strlcpy(spk_voice, cur_prof->tts_voice, sizeof(spk_voice));
        }
        if (!spk_lang[0] && cur_prof->preferred_lang[0]) {
            rosie_strlcpy(spk_lang, cur_prof->preferred_lang, sizeof(spk_lang));
        }
        if (cur_prof->agent_prompt[0]) {
            rosie_strlcpy(spk_prompt, cur_prof->agent_prompt, sizeof(spk_prompt));
        }
    }

    is_locked    = la->identity.privacy.locked;
    is_incognito = la->identity.privacy.incognito;
    is_hushed    = la->identity.privacy.auto_hushed;
    auto_hush_on = la->privacy_auto_hush_enabled;
    qs_hour      = la->identity.privacy.quiet_start_hour;
    qe_hour      = la->identity.privacy.quiet_end_hour;
    idle_min     = la->identity.idle_lock_ms / 60000LL;
    prof_count   = la->spk_vault.count;

    if (allow_prof_list && prof_count > 0u) {
        RosieStr pl;
        rosie_str_init(&pl, 256u);
        for (size_t i = 0u; i < prof_count && i < 8u; i++) {
            const RosieSpeakerProfile *p = &la->spk_vault.items[i];
            if (!p->name[0]) continue;
            rosie_str_append_fmt(&pl, "%s%s(%s",
                                 pl.len > 0u ? ", " : "",
                                 p->name,
                                 rosie_role_name(p->role));
            if (p->tts_voice[0])      rosie_str_append_fmt(&pl, ",v=%s", p->tts_voice);
            if (p->preferred_lang[0]) rosie_str_append_fmt(&pl, ",l=%s", p->preferred_lang);
            rosie_str_append_char(&pl, ')');
        }
        if (pl.data) rosie_strlcpy(profiles_line, pl.data, sizeof(profiles_line));
        rosie_str_clear(&pl);
    }
    pthread_mutex_unlock(&la->identity_mu);

    const char *priv_mode = is_locked    ? "locked"
                          : is_incognito ? "incognito"
                          : is_hushed    ? "auto_hushed"
                                         : "normal";
    rosie_str_append_fmt(&sb, "active_speaker: %s (role=%s, voice=%s, lang=%s)\n",
                         spk_name,
                         rosie_role_name(tout->effective_role),
                         spk_voice[0] ? spk_voice : "default",
                         spk_lang[0] ? spk_lang : ((cur_lang && *cur_lang) ? cur_lang : "auto"));
    if (spk_prompt[0]) {
        rosie_str_append_fmt(&sb, "speaker_instructions: %s\n", spk_prompt);
    }

    if (qs_hour != qe_hour) {
        rosie_str_append_fmt(&sb, "privacy: mode=%s, auto_hush=%s, quiet_hours=%02d:00-%02d:00, idle_lock_min=%lld\n",
                             priv_mode, auto_hush_on ? "on" : "off",
                             qs_hour, qe_hour, (long long)idle_min);
    } else {
        rosie_str_append_fmt(&sb, "privacy: mode=%s, auto_hush=%s, quiet_hours=off, idle_lock_min=%lld\n",
                             priv_mode, auto_hush_on ? "on" : "off", (long long)idle_min);
    }

    if (!allow_prof_list) {
        rosie_str_append(&sb, "profiles: restricted\n");
    } else if (profiles_line[0]) {
        rosie_str_append_fmt(&sb, "profiles (%zu): %s\n", prof_count, profiles_line);
    } else {
        rosie_str_append(&sb, "profiles (0): none enrolled\n");
    }

    if ((tout->authz.caps_mask & ROSIE_CAP_IOT) != 0u) {
        char iot_line[320] = "";
        size_t iot_count = 0u;
        bool iot_en = false;
        pthread_mutex_lock(&la->iot_mu);
        (void)agent_iot_reload_if_changed(&la->iot_hub, &la->iot_rt);
        iot_en = la->iot_hub.enabled;
        iot_count = la->iot_hub.count;
        if (iot_en && iot_count > 0u) {
            RosieStr il;
            rosie_str_init(&il, 320u);
            for (size_t i = 0u; i < iot_count && i < 12u; i++) {
                const RosieIotDevice *d = &la->iot_hub.devices[i];
                const char *dname = d->name[0] ? d->name : d->id;
                if (!dname[0]) continue;
                if (d->room[0]) {
                    rosie_str_append_fmt(&il, "%s%s [%s,%s]",
                                         il.len > 0u ? ", " : "",
                                         dname, d->room, agent_iot_kind_name(d->kind));
                } else {
                    rosie_str_append_fmt(&il, "%s%s [%s]",
                                         il.len > 0u ? ", " : "",
                                         dname, agent_iot_kind_name(d->kind));
                }
            }
            if (il.data) rosie_strlcpy(iot_line, il.data, sizeof(iot_line));
            rosie_str_clear(&il);
        }
        pthread_mutex_unlock(&la->iot_mu);
        if (iot_en && iot_line[0]) {
            rosie_str_append_fmt(&sb, "smart_home (%zu): %s\n", iot_count, iot_line);
        } else {
            rosie_str_append(&sb, "smart_home: none\n");
        }
    } else {
        rosie_str_append(&sb, "smart_home: restricted\n");
    }

    /* M78: Inject probed OS control plane capabilities so Rosie knows exact host subsystems. */
    if (la->bus_ready) {
        char oscaps[256] = "";
        if (rosie_os_ctrl_format_caps(&la->os_ctrl, oscaps, sizeof(oscaps)) > 0u) {
            rosie_str_append(&sb, oscaps);
            rosie_str_append_char(&sb, '\n');
        }
    }

    /* M76: Inject mtime-cached Drop-Vault inventory (`VAULT_FILES:`) when not incognito! */
    if (!tout->authz.incognito) {
        char vinv[420] = "";
        const uint8_t *ek = la->has_enc_key ? la->enc_key : NULL;
        if (agent_vault_cache_inventory(&la->vault_cache, &tout->authz, ek, vinv, sizeof(vinv)) > 0u) {
            rosie_str_append(&sb, vinv);
        }
    }

    rosie_strlcpy(out, sb.data ? sb.data : "", out_cap);
    rosie_str_clear(&sb);
}

static bool agent_parse_known_dir_kind(const char *s, RosieKnownDir *out) {
    if (!s || !*s || !out) return false;
    if (rosie_str_ieq(s, "home"))      { *out = ROSIE_KDIR_HOME; return true; }
    if (rosie_str_ieq(s, "desktop"))   { *out = ROSIE_KDIR_DESKTOP; return true; }
    if (rosie_str_ieq(s, "downloads")) { *out = ROSIE_KDIR_DOWNLOADS; return true; }
    if (rosie_str_ieq(s, "documents")) { *out = ROSIE_KDIR_DOCUMENTS; return true; }
    if (rosie_str_ieq(s, "pictures"))  { *out = ROSIE_KDIR_PICTURES; return true; }
    if (rosie_str_ieq(s, "music"))     { *out = ROSIE_KDIR_MUSIC; return true; }
    return false;
}

static bool agent_normalize_voice_id(const char *raw, char *out, size_t cap) {
    if (!raw || !out || cap < 4u) return false;
    char tmp[16];
    rosie_strlcpy(tmp, raw, sizeof(tmp));
    rosie_str_trim_inplace(tmp);
    static const char *const k_voices[] = { "F1", "F2", "F3", "M1", "M2" };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_voices); i++) {
        if (rosie_str_ieq(tmp, k_voices[i])) {
            rosie_strlcpy(out, k_voices[i], cap);
            return true;
        }
    }
    return false;
}

static bool agent_normalize_lang_pref(const char *raw, char *out, size_t cap) {
    if (!raw || !out || cap < 8u) return false;
    char tmp[16];
    rosie_strlcpy(tmp, raw, sizeof(tmp));
    rosie_str_trim_inplace(tmp);
    if (!tmp[0]) return false;
    if (rosie_str_ieq(tmp, "auto") || rosie_str_ieq(tmp, "default") || rosie_str_ieq(tmp, "none")) {
        out[0] = '\0';
        return true;
    }
    size_t len = strlen(tmp);
    if (len < 2u || len > 8u) return false;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)tmp[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
        if (!ok) return false;
        if (c >= 'A' && c <= 'Z') tmp[i] = (char)(c + ('a' - 'A'));
    }
    rosie_strlcpy(out, tmp, cap);
    return true;
}

/* Fallback summary when vault RAG hits exist but LLM synthesis is unavailable:
 * lists matched filenames cleanly in spoken prose and NEVER dumps raw markdown/code! */
static void agent_summarize_vault_filenames(const char *vault_ctx, bool is_tr, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    char names[4][64];
    size_t n_names = 0u;
    if (vault_ctx) {
        const char *p = vault_ctx;
        while (*p && n_names < 4u) {
            const char *tag = strstr(p, "- [");
            if (!tag) break;
            tag += 3;
            const char *end = tag;
            while (*end && *end != ' ' && *end != ']' && *end != '\n') end++;
            size_t len = (size_t)(end - tag);
            if (len > 0u) {
                char fn[64];
                if (len >= sizeof(fn)) len = sizeof(fn) - 1u;
                memcpy(fn, tag, len);
                fn[len] = '\0';
                bool dup = false;
                for (size_t i = 0u; i < n_names; i++) {
                    if (strcmp(names[i], fn) == 0) { dup = true; break; }
                }
                if (!dup) {
                    rosie_strlcpy(names[n_names++], fn, sizeof(names[0]));
                }
            }
            p = (*end) ? (end + 1) : end;
        }
    }
    if (n_names == 0u) {
        rosie_strlcpy(out,
                      is_tr ? "Kasanda eşleşen notlar buldum ama şu an özetleyemedim."
                            : "I found matching notes in your vault, though I couldn't summarize them just now.",
                      cap);
        return;
    }
    char list[300] = "";
    for (size_t i = 0u; i < n_names; i++) {
        size_t cur = strlen(list);
        snprintf(list + cur, sizeof(list) - cur, "%s%s", i > 0u ? ", " : "", names[i]);
    }
    if (is_tr) {
        snprintf(out, cap, "Kasanda bununla ilgili şu dosyaları buldum: %s.", list);
    } else {
        snprintf(out, cap, "I found matching notes in your vault, including %s.", list);
    }
}

/* Execute M73 self-aware structured intents (`privacy|profile|vault|os|iot`) with full RBAC + audit! */
static bool os_op_is_sys_shorthand(const char *op) {
    if (!op || !*op) return false;
    char v[64];
    size_t l = strcspn(op, "|: ");
    if (l == 0u || l >= sizeof(v)) return false;
    memcpy(v, op, l);
    v[l] = '\0';
    return rosie_os_ctrl_is_valid_verb(v);
}

static void agent_execute_chat_structured_intents(RosieLinuxAgent *la,
                                                  RosieTurnOutcome *tout,
                                                  const char *cur_lang,
                                                  const char *user_utterance,
                                                  uint64_t turn_cancel_gen,
                                                  bool *suppress_disk_io,
                                                  RosieChatReply *reply_out) {
    if (!la || !la->bus_ready || !tout || !reply_out) return;
    bool is_tr = (cur_lang && strncmp(cur_lang, "tr", 2) == 0);
    bool is_member = (tout->effective_role == ROSIE_ROLE_OWNER ||
                      tout->effective_role == ROSIE_ROLE_TRUSTED);

    /* 1. "privacy": incognito_on | incognito_off | lock | status */
    if (reply_out->privacy_op[0]) {
        char op[32];
        rosie_strlcpy(op, reply_out->privacy_op, sizeof(op));
        rosie_str_trim_inplace(op);
        reply_out->task[0] = '\0';
        reply_out->streamed_spoken_len = 0u;

        if (rosie_str_ieq(op, "status")) {
            bool locked = false, incog = false, hushed = false, ah_en = true;
            char hreason[64] = "";
            int qs = 0, qe = 0;
            int64_t idle_min = 0;
            pthread_mutex_lock(&la->identity_mu);
            locked   = la->identity.privacy.locked;
            incog    = la->identity.privacy.incognito;
            hushed   = la->identity.privacy.auto_hushed;
            ah_en    = la->privacy_auto_hush_enabled;
            qs       = la->identity.privacy.quiet_start_hour;
            qe       = la->identity.privacy.quiet_end_hour;
            idle_min = la->identity.idle_lock_ms / 60000LL;
            rosie_strlcpy(hreason, la->identity.privacy.hush_reason, sizeof(hreason));
            pthread_mutex_unlock(&la->identity_mu);

            if (is_tr) {
                snprintf(reply_out->say, sizeof(reply_out->say),
                         "Gizlilik durumu: %s. Otomatik sessiz %s%s. Boşta kilit %s.",
                         locked ? "kilitli" : (incog ? "gizli mod açık" : (hushed ? "otomatik sessiz aktif" : "normal")),
                         ah_en ? "açık" : "kapalı",
                         (qs != qe) ? ", sessiz saatler etkin" : "",
                         (idle_min > 0) ? "etkin" : "kapalı");
            } else {
                snprintf(reply_out->say, sizeof(reply_out->say),
                         "Privacy status: %s%s%s. Auto-hush is %s, quiet hours are %s, idle lock is %s.",
                         locked ? "panic locked" : (incog ? "incognito mode on" : (hushed ? "auto-hushed" : "normal")),
                         (hushed && hreason[0]) ? " (" : "",
                         (hushed && hreason[0]) ? hreason : "",
                         ah_en ? "enabled" : "off",
                         (qs != qe) ? "enabled" : "off",
                         (idle_min > 0) ? "enabled" : "off");
                if (hushed && hreason[0]) {
                    /* Ensure closing paren isn't missing if hushed */
                    char fix[sizeof(reply_out->say)];
                    snprintf(fix, sizeof(fix),
                             "Privacy status: auto-hushed (%s). Auto-hush is %s, quiet hours are %s, idle lock is %s.",
                             hreason, ah_en ? "enabled" : "off",
                             (qs != qe) ? "enabled" : "off",
                             (idle_min > 0) ? "enabled" : "off");
                    rosie_strlcpy(reply_out->say, fix, sizeof(reply_out->say));
                }
            }
        } else if (rosie_str_ieq(op, "incognito_on") || rosie_str_ieq(op, "incognito-on") ||
                   rosie_str_ieq(op, "on")) {
            if (!is_member) {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         "privacy.incognito_on", "session", ROSIE_AUTHZ_DENY, "role_denied");
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Gizli modu değiştirmek için yetkili profil gerekiyor."
                                    : "Only the owner or a trusted profile can toggle incognito mode.",
                              sizeof(reply_out->say));
            } else {
                rosie_linux_agent_set_incognito(la, true);
                if (suppress_disk_io) *suppress_disk_io = true;
                tout->authz.incognito = true;
                if (!reply_out->say[0]) {
                    rosie_strlcpy(reply_out->say,
                                  is_tr ? "Gizli mod açıldı." : "Incognito mode is now on.",
                                  sizeof(reply_out->say));
                }
            }
        } else if (rosie_str_ieq(op, "incognito_off") || rosie_str_ieq(op, "incognito-off") ||
                   rosie_str_ieq(op, "off")) {
            if (!is_member) {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         "privacy.incognito_off", "session", ROSIE_AUTHZ_DENY, "role_denied");
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Gizli modu değiştirmek için yetkili profil gerekiyor."
                                    : "Only the owner or a trusted profile can toggle incognito mode.",
                              sizeof(reply_out->say));
            } else {
                rosie_linux_agent_set_incognito(la, false);
                bool still_supp = agent_privacy_is_hushed_or_incognito(la);
                if (suppress_disk_io) *suppress_disk_io = still_supp;
                tout->authz.incognito = still_supp;
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         "privacy.incognito_off", "session", ROSIE_AUTHZ_ALLOW, "ok");
                if (!reply_out->say[0]) {
                    rosie_strlcpy(reply_out->say,
                                  is_tr ? "Gizli mod kapatıldı." : "Incognito mode is now off.",
                                  sizeof(reply_out->say));
                }
            }
        } else if (rosie_str_ieq(op, "lock") || rosie_str_ieq(op, "panic_lock") ||
                   rosie_str_ieq(op, "panic")) {
            if (!is_member) {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         "privacy.lock", "session", ROSIE_AUTHZ_DENY, "role_denied");
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Oturumu kilitlemek için yetkili profil gerekiyor."
                                    : "Only the owner or a trusted profile can engage panic lock.",
                              sizeof(reply_out->say));
            } else {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         "privacy.lock", "session", ROSIE_AUTHZ_ALLOW, "panic_lock");
                rosie_linux_agent_panic_lock(la);
                if (suppress_disk_io) *suppress_disk_io = true;
                tout->authz.incognito = true;
                if (!reply_out->say[0]) {
                    rosie_strlcpy(reply_out->say,
                                  is_tr ? "Rosie kilitlendi." : "Rosie is now locked.",
                                  sizeof(reply_out->say));
                }
            }
        }
        return;
    }

    /* 2. "profile": whoami | list | set_voice:<F1|F2|F3|M1|M2> | set_lang:<code|auto> */
    if (reply_out->profile_op[0]) {
        char op[96];
        rosie_strlcpy(op, reply_out->profile_op, sizeof(op));
        rosie_str_trim_inplace(op);
        reply_out->task[0] = '\0';
        reply_out->streamed_spoken_len = 0u;

        if (rosie_str_ieq(op, "whoami")) {
            char spk[64] = "";
            char vpref[48] = "";
            char lpref[16] = "";
            pthread_mutex_lock(&la->identity_mu);
            agent_reload_spk_vault_locked(la);
            if (tout->turn_speaker[0]) rosie_strlcpy(spk, tout->turn_speaker, sizeof(spk));
            else if (la->identity.session_owner[0]) rosie_strlcpy(spk, la->identity.session_owner, sizeof(spk));
            else rosie_strlcpy(spk, "Guest", sizeof(spk));
            const RosieSpeakerProfile *p = rosie_spk_vault_find(&la->spk_vault, spk, NULL);
            if (p) {
                rosie_strlcpy(vpref, p->tts_voice, sizeof(vpref));
                rosie_strlcpy(lpref, p->preferred_lang, sizeof(lpref));
            }
            pthread_mutex_unlock(&la->identity_mu);
            const char *rname = rosie_role_name(tout->effective_role);
            if (is_tr) {
                snprintf(reply_out->say, sizeof(reply_out->say),
                         "Şu an %s olarak konuşuyorsun, rolün %s. Ses tercihin %s, dil tercihin %s.",
                         spk, rname,
                         vpref[0] ? vpref : "varsayılan",
                         lpref[0] ? lpref : "otomatik");
            } else {
                snprintf(reply_out->say, sizeof(reply_out->say),
                         "You are speaking as %s with role %s. Preferred voice is %s and language is %s.",
                         spk, rname,
                         vpref[0] ? vpref : "default",
                         lpref[0] ? lpref : "auto");
            }
        } else if (rosie_str_ieq(op, "list")) {
            if (!is_member) {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         "profile.list", "speakers", ROSIE_AUTHZ_DENY, "role_denied");
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Kayıtlı profilleri görmek için yetkili profil gerekiyor."
                                    : "You need an owner or trusted profile to list enrolled voice profiles.",
                              sizeof(reply_out->say));
            } else {
                RosieStr sb;
                rosie_str_init(&sb, 384u);
                size_t cnt = 0u;
                pthread_mutex_lock(&la->identity_mu);
                agent_reload_spk_vault_locked(la);
                cnt = la->spk_vault.count;
                for (size_t i = 0u; i < cnt && i < 10u; i++) {
                    const RosieSpeakerProfile *p = &la->spk_vault.items[i];
                    if (!p->name[0]) continue;
                    rosie_str_append_fmt(&sb, "%s%s (%s)",
                                         sb.len > 0u ? ", " : "",
                                         p->name, rosie_role_name(p->role));
                }
                pthread_mutex_unlock(&la->identity_mu);
                if (cnt == 0u || !sb.data || !sb.data[0]) {
                    rosie_strlcpy(reply_out->say,
                                  is_tr ? "Henüz kayıtlı bir ses profili yok."
                                        : "No voice profiles are enrolled yet.",
                                  sizeof(reply_out->say));
                } else if (is_tr) {
                    snprintf(reply_out->say, sizeof(reply_out->say),
                             "Kayıtlı %zu ses profili var: %s.", cnt, sb.data);
                } else {
                    snprintf(reply_out->say, sizeof(reply_out->say),
                             "There %s %zu enrolled voice profile%s: %s.",
                             (cnt == 1u) ? "is" : "are", cnt, (cnt == 1u) ? "" : "s", sb.data);
                }
                rosie_str_clear(&sb);
            }
        } else if (strncmp(op, "rename:", 7) == 0) {
            char new_nm[64];
            rosie_strlcpy(new_nm, op + 7, sizeof(new_nm));
            rosie_str_trim_inplace(new_nm);
            if (!is_member) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Profil adını değiştirmek için yetkili bir profil gerekiyor."
                                    : "Only an owner or trusted profile can rename a voice profile.",
                              sizeof(reply_out->say));
            } else if (!new_nm[0]) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Yeni profil adını belirtmelisin."
                                    : "Please specify the new name for your profile.",
                              sizeof(reply_out->say));
            } else {
                bool renamed = false;
                char old_nm[64] = "";
                pthread_mutex_lock(&la->identity_mu);
                agent_reload_spk_vault_locked(la);
                if (tout->turn_speaker[0]) rosie_strlcpy(old_nm, tout->turn_speaker, sizeof(old_nm));
                else if (la->identity.session_owner[0]) rosie_strlcpy(old_nm, la->identity.session_owner, sizeof(old_nm));
                else {
                    const RosieSpeakerProfile *op_own = rosie_spk_vault_find_owner(&la->spk_vault, NULL);
                    rosie_strlcpy(old_nm, (op_own && op_own->name[0]) ? op_own->name : "You", sizeof(old_nm));
                }
                if (rosie_spk_vault_rename(&la->spk_vault, old_nm, new_nm) &&
                    la->spk_vault_path[0] &&
                    rosie_spk_vault_save(&la->spk_vault, la->spk_vault_path)) {
                    la->spk_vault_mtime_us = rosie_fs_mtime_us(la->spk_vault_path);
                    if (rosie_str_ieq(la->identity.session_owner, old_nm)) {
                        rosie_strlcpy(la->identity.session_owner, new_nm, sizeof(la->identity.session_owner));
                    }
                    rosie_strlcpy(tout->turn_speaker, new_nm, sizeof(tout->turn_speaker));
                    rosie_strlcpy(tout->authz.identity_id, new_nm, sizeof(tout->authz.identity_id));
                    renamed = true;
                }
                pthread_mutex_unlock(&la->identity_mu);
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         "profile.rename", old_nm,
                                         renamed ? ROSIE_AUTHZ_ALLOW : ROSIE_AUTHZ_DENY, new_nm);
                if (renamed) {
                    if (is_tr) snprintf(reply_out->say, sizeof(reply_out->say), "Profil adın %s olarak güncellendi.", new_nm);
                    else       snprintf(reply_out->say, sizeof(reply_out->say), "Renamed your profile to %s.", new_nm);
                } else {
                    rosie_strlcpy(reply_out->say,
                                  is_tr ? "Profil adı değiştirilemedi."
                                        : "I couldn't rename that profile.",
                                  sizeof(reply_out->say));
                }
            }
        } else if (strncmp(op, "set_voice:", 10) == 0 || strncmp(op, "set_lang:", 9) == 0) {
            bool is_voice = (strncmp(op, "set_voice:", 10) == 0);
            const char *val_raw = is_voice ? (op + 10) : (op + 9);
            const char *audit_verb = is_voice ? "profile.set_voice" : "profile.set_lang";
            char norm[16] = "";
            bool valid = is_voice ? agent_normalize_voice_id(val_raw, norm, sizeof(norm))
                                  : agent_normalize_lang_pref(val_raw, norm, sizeof(norm));

            char target[64] = "";
            pthread_mutex_lock(&la->identity_mu);
            agent_reload_spk_vault_locked(la);
            if (tout->turn_speaker[0]) rosie_strlcpy(target, tout->turn_speaker, sizeof(target));
            else if (la->identity.session_owner[0]) rosie_strlcpy(target, la->identity.session_owner, sizeof(target));
            bool role_ok = is_member && target[0] && !rosie_str_ieq(target, "sandbox");
            bool updated = false;
            bool saved   = false;
            if (role_ok && valid) {
                updated = rosie_spk_vault_set_prefs(&la->spk_vault, target,
                                                    is_voice ? NULL : norm,
                                                    is_voice ? norm : NULL);
                if (updated && la->spk_vault_path[0]) {
                    saved = rosie_spk_vault_save(&la->spk_vault, la->spk_vault_path);
                    if (saved) {
                        la->spk_vault_mtime_us = rosie_fs_mtime_us(la->spk_vault_path);
                    }
                }
                if (updated && saved) {
                    if (is_voice) {
                        rosie_strlcpy(tout->tts_voice, norm, sizeof(tout->tts_voice));
                        rosie_strlcpy(la->last_outcome.tts_voice, norm, sizeof(la->last_outcome.tts_voice));
                    } else {
                        rosie_strlcpy(tout->preferred_lang, norm, sizeof(tout->preferred_lang));
                        rosie_strlcpy(la->last_outcome.preferred_lang, norm, sizeof(la->last_outcome.preferred_lang));
                    }
                }
            }
            pthread_mutex_unlock(&la->identity_mu);

            if (!role_ok) {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         audit_verb, target[0] ? target : "sandbox",
                                         ROSIE_AUTHZ_DENY, "role_denied");
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Profil tercihlerini güncellemek için yetkili bir profil gerekiyor."
                                    : "Only an owner or trusted profile can update voice or language preferences.",
                              sizeof(reply_out->say));
            } else if (!valid) {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         audit_verb, val_raw, ROSIE_AUTHZ_DENY, "invalid_value");
                rosie_strlcpy(reply_out->say,
                              is_voice
                                  ? (is_tr ? "Geçerli ses seçenekleri F1, F2, F3, M1 veya M2."
                                           : "Valid voices are F1, F2, F3, M1, or M2.")
                                  : (is_tr ? "Geçerli bir dil kodu veya otomatik belirtmelisin."
                                           : "Please specify a valid language code or auto."),
                              sizeof(reply_out->say));
            } else if (!updated) {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         audit_verb, target, ROSIE_AUTHZ_ALLOW, "profile_not_enrolled");
                if (is_tr) {
                    snprintf(reply_out->say, sizeof(reply_out->say),
                             "%s için henüz kayıtlı bir ses profili bulunamadı. Önce Rosie Menüsü üzerinden sesini kaydedebilirsin.",
                             target);
                } else {
                    snprintf(reply_out->say, sizeof(reply_out->say),
                             "No enrolled voice profile was found for %s yet. Enroll your voice in the Rosie Menu first.",
                             target);
                }
            } else if (!saved) {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         audit_verb, target, ROSIE_AUTHZ_ALLOW, "save_failed");
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Profil değişikliği diske kaydedilemedi."
                                    : "I could not save your profile preference to disk.",
                              sizeof(reply_out->say));
            } else {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         audit_verb, target, ROSIE_AUTHZ_ALLOW,
                                         norm[0] ? norm : "auto");
                if (!is_voice && norm[0]) {
                    pthread_mutex_lock(&la->chat_mu);
                    rosie_strlcpy(la->chat.last_lang, norm, sizeof(la->chat.last_lang));
                    pthread_mutex_unlock(&la->chat_mu);
                }
                if (is_voice) {
                    if (is_tr) snprintf(reply_out->say, sizeof(reply_out->say), "%s profilinin sesi %s olarak kaydedildi.", target, norm);
                    else       snprintf(reply_out->say, sizeof(reply_out->say), "Updated %s's preferred voice to %s.", target, norm);
                } else {
                    const char *dl = norm[0] ? norm : (is_tr ? "otomatik" : "auto");
                    if (is_tr) snprintf(reply_out->say, sizeof(reply_out->say), "%s profilinin dili %s olarak kaydedildi.", target, dl);
                    else       snprintf(reply_out->say, sizeof(reply_out->say), "Updated %s's preferred language to %s.", target, dl);
                }
            }
        }
        return;
    }

    /* 3. "vault": search:<query> | open_private | open_shared */
    if (reply_out->vault_op[0]) {
        char op[256];
        rosie_strlcpy(op, reply_out->vault_op, sizeof(op));
        rosie_str_trim_inplace(op);
        reply_out->task[0] = '\0';
        if (reply_out->streamed_spoken_len > 0u) {
            pthread_mutex_lock(&la->chat_mu);
            RosieLinuxChatStreamTtsCb tcb = la->chat_stream_tts_cb;
            void                     *tud = la->chat_stream_tts_ud;
            pthread_mutex_unlock(&la->chat_mu);
            if (tcb) tcb(NULL, tud);
        }
        reply_out->streamed_spoken_len = 0u;

        if (strncmp(op, "search:", 7) == 0) {
            const char *query = op + 7;
            while (*query == ' ') query++;
            if (!*query) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Kasada ne aramamı istersin?" : "What should I search for in your vault?",
                              sizeof(reply_out->say));
                return;
            }
            RosieActionReq areq;
            RosieActionRes ares;
            memset(&areq, 0, sizeof(areq));
            memset(&ares, 0, sizeof(ares));
            rosie_strlcpy(areq.verb, "vault.search", sizeof(areq.verb));
            rosie_strlcpy(areq.arg1, query, sizeof(areq.arg1));
            bool ok = rosie_action_bus_dispatch(&la->action_bus, &tout->authz, &areq, &ares);
            if (ares.authz != ROSIE_AUTHZ_ALLOW) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Bu profilin kişisel kasayı arama yetkisi yok."
                                    : "Your current profile does not have permission to search the vault.",
                              sizeof(reply_out->say));
            } else {
                /* M76: If BM25 got 0 hits on a generic query ("what's in my vault?"), fall back to
                 * authorized Drop-Vault inventory + opening previews instead of saying "not found"! */
                char fallback_ctx[2048] = "";
                const char *vctx_ptr = (ok && ares.output[0]) ? ares.output : NULL;
                if (!vctx_ptr && !tout->authz.incognito) {
                    const uint8_t *ek = la->has_enc_key ? la->enc_key : NULL;
                    if (rosie_runtime_vault_search_or_overview(&tout->authz, ek, query,
                                                               fallback_ctx, sizeof(fallback_ctx)) > 0u) {
                        vctx_ptr = fallback_ctx;
                    }
                }
                if (vctx_ptr && vctx_ptr[0]) {
                    if (agent_chat_turn_cancelled(la, turn_cancel_gen)) return;
                    static const char *const k_vault_synth_sys =
                        "You are Rosie, a continuous hands-free voice chat assistant. "
                        "Answer the user's question naturally in 2 to 4 concise spoken sentences using ONLY the provided vault excerpts or inventory. "
                        "NEVER read raw code, file syntax, markdown, backticks, headers, or symbol lists aloud; summarize what the files contain in plain conversational speech. "
                        "Reply ONLY in the user's language as plain spoken text (no JSON, no markdown, no bullets).";
                    char *sprompt = (char *)calloc(1u, 3200u);
                    char *sraw    = (char *)calloc(1u, 1536u);
                    bool synthesized = false;
                    if (sprompt && sraw) {
                        const char *qtext = (user_utterance && *user_utterance) ? user_utterance : query;
                        snprintf(sprompt, 3200u,
                                 "VAULT_SYNTHESIS_CONTEXT:\n%.2200s\n\nUSER_LANGUAGE: %s\nUSER_QUESTION: %.320s\n",
                                 vctx_ptr,
                                 (cur_lang && *cur_lang) ? cur_lang : "en",
                                 qtext);
                        if (lx_decide_next(la, k_vault_synth_sys, sprompt, sraw, 1536u) &&
                            !agent_chat_turn_cancelled(la, turn_cancel_gen) && sraw[0]) {
                            RosieChatReply tmp_rep;
                            memset(&tmp_rep, 0, sizeof(tmp_rep));
                            if (rosie_chat_parse_reply(sraw, &tmp_rep) && tmp_rep.say[0]) {
                                rosie_strlcpy(reply_out->say, tmp_rep.say, sizeof(reply_out->say));
                                synthesized = true;
                            } else {
                                char clean[sizeof(reply_out->say)] = "";
                                rosie_chat_sanitize_speech(sraw, clean, sizeof(clean));
                                if (clean[0]) {
                                    rosie_strlcpy(reply_out->say, clean, sizeof(reply_out->say));
                                    synthesized = true;
                                }
                            }
                        }
                    }
                    free(sprompt);
                    free(sraw);
                    if (!synthesized && !agent_chat_turn_cancelled(la, turn_cancel_gen)) {
                        agent_summarize_vault_filenames(vctx_ptr, is_tr,
                                                        reply_out->say, sizeof(reply_out->say));
                    }
                } else {
                    rosie_strlcpy(reply_out->say,
                                  is_tr ? "Kasadaki dosyalarında eşleşen bir kayıt bulamadım."
                                        : "I didn't find any matching notes or files in your vault.",
                                  sizeof(reply_out->say));
                }
            }
        } else if (rosie_str_ieq(op, "open_private") || rosie_str_ieq(op, "open_shared")) {
            bool shared = rosie_str_ieq(op, "open_shared");
            uint32_t need_cap = shared ? ROSIE_CAP_FILES_EVERYONE : ROSIE_CAP_FILES_PRIVATE;
            char reason[128] = "";
            RosieAuthzDecision dec = rosie_authz_check_cap(&tout->authz, need_cap, false,
                                                           reason, sizeof(reason));
            if (dec != ROSIE_AUTHZ_ALLOW || !tout->authz.data_dir[0]) {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         shared ? "vault.open_shared" : "vault.open_private",
                                         shared ? "everyone" : tout->authz.identity_id,
                                         dec, reason[0] ? reason : "denied");
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Bu kasa klasörünü açma yetkin yok."
                                    : "Your current profile does not have permission to open that vault folder.",
                              sizeof(reply_out->say));
                return;
            }
            const char *sub = shared ? "everyone"
                                     : (tout->authz.role == ROSIE_ROLE_OWNER
                                            ? "owner"
                                            : rosie_authz_canon_identity(tout->authz.identity_id, tout->authz.role));
            if (!sub || !*sub) sub = "owner";
            char vpath[640];
            snprintf(vpath, sizeof(vpath), "%s/files/%.64s", tout->authz.data_dir, sub);
            /* If a renamed owner already placed files under files/<identity_id> while files/owner is absent, open that. */
            if (!shared && tout->authz.role == ROSIE_ROLE_OWNER &&
                tout->authz.identity_id[0] && !rosie_str_ieq(tout->authz.identity_id, "owner")) {
                char alt_path[640];
                snprintf(alt_path, sizeof(alt_path), "%s/files/%.64s", tout->authz.data_dir, tout->authz.identity_id);
                if (!rosie_fs_exists(vpath) && rosie_fs_exists(alt_path)) {
                    rosie_strlcpy(vpath, alt_path, sizeof(vpath));
                }
            }
            (void)g_mkdir_with_parents(vpath, 0700);
            (void)chmod(vpath, 0700);

            bool opened = false;
            if ((tout->authz.caps_mask & ROSIE_CAP_DESKTOP_ACT) != 0u) {
                RosieActionReq areq;
                RosieActionRes ares;
                memset(&areq, 0, sizeof(areq));
                memset(&ares, 0, sizeof(ares));
                rosie_strlcpy(areq.verb, "os.open_file", sizeof(areq.verb));
                rosie_strlcpy(areq.arg1, vpath, sizeof(areq.arg1));
                opened = rosie_action_bus_dispatch(&la->action_bus, &tout->authz, &areq, &ares) && ares.ok;
            } else {
                char canon[512] = "";
                RosieAuthzDecision pdec = rosie_authz_check_path(&tout->authz, vpath, ROSIE_OP_READ,
                                                                 canon, sizeof(canon),
                                                                 reason, sizeof(reason));
                if (pdec == ROSIE_AUTHZ_ALLOW && canon[0]) {
                    opened = rosie_os_open_folder(canon);
                }
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         shared ? "vault.open_shared" : "vault.open_private",
                                         canon[0] ? canon : vpath, pdec,
                                         opened ? "ok" : (reason[0] ? reason : "open_failed"));
            }
            if (!opened) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Kasa klasörü açılamadı." : "I couldn't open the vault folder.",
                              sizeof(reply_out->say));
            } else if (!reply_out->say[0]) {
                rosie_strlcpy(reply_out->say,
                              shared ? (is_tr ? "Paylaşılan kasa klasörünü açıyorum." : "Opening the shared vault folder.")
                                     : (is_tr ? "Kişisel kasa klasörünü açıyorum." : "Opening your private vault folder."),
                              sizeof(reply_out->say));
            }
        }
        return;
    }

    /* 4. "os": deeplink:<settings.*> | known_dir:<...> | app:<name> | sys:<verb>|<arg1>|<arg2> */
    if (reply_out->os_op[0]) {
        char op[256];
        rosie_strlcpy(op, reply_out->os_op, sizeof(op));
        rosie_str_trim_inplace(op);
        reply_out->task[0] = '\0';
        reply_out->streamed_spoken_len = 0u;

        if (strncmp(op, "deeplink:", 9) == 0) {
            const char *dl_id = op + 9;
            while (*dl_id == ' ') dl_id++;
            RosieActionReq areq;
            RosieActionRes ares;
            memset(&areq, 0, sizeof(areq));
            memset(&ares, 0, sizeof(ares));
            rosie_strlcpy(areq.verb, "os.deep_link", sizeof(areq.verb));
            rosie_strlcpy(areq.arg1, dl_id, sizeof(areq.arg1));
            bool ok = rosie_action_bus_dispatch(&la->action_bus, &tout->authz, &areq, &ares);
            if (ares.authz != ROSIE_AUTHZ_ALLOW) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Sistem ayarlarını açmak için yönetici profili gerekiyor."
                                    : "Only the owner profile can open system settings.",
                              sizeof(reply_out->say));
            } else if (!ok) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Bu sistem ayarı doğrudan açılamadı."
                                    : "I couldn't open that settings page directly.",
                              sizeof(reply_out->say));
            } else if (!reply_out->say[0]) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Ayarları açıyorum." : "Opening settings now.",
                              sizeof(reply_out->say));
            }
        } else if (strncmp(op, "known_dir:", 10) == 0) {
            const char *kname = op + 10;
            while (*kname == ' ') kname++;
            RosieKnownDir kdir = ROSIE_KDIR_HOME;
            if (!agent_parse_known_dir_kind(kname, &kdir)) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Bilinmeyen klasör adı." : "I don't recognize that standard folder name.",
                              sizeof(reply_out->say));
                return;
            }
            char reason[128] = "";
            RosieAuthzDecision d1 = rosie_authz_check_cap(&tout->authz, ROSIE_CAP_OS_READ, false,
                                                          reason, sizeof(reason));
            RosieAuthzDecision d2 = rosie_authz_check_cap(&tout->authz, ROSIE_CAP_DESKTOP_ACT, false,
                                                          reason, sizeof(reason));
            if (d1 != ROSIE_AUTHZ_ALLOW || d2 != ROSIE_AUTHZ_ALLOW) {
                (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                         "os.known_dir", kname, ROSIE_AUTHZ_DENY,
                                         reason[0] ? reason : "role_denied");
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Bu klasörü açmak için sahip profili gerekiyor."
                                    : "Only the owner profile can open desktop folders.",
                              sizeof(reply_out->say));
                return;
            }
            char dir_path[512] = "";
            if (!rosie_os_known_dir(kdir, dir_path, sizeof(dir_path)) || !dir_path[0]) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Klasör yolu çözümlenemedi." : "I couldn't locate that folder.",
                              sizeof(reply_out->say));
                return;
            }
            RosieAuthzCtx dir_authz = tout->authz;
            if (dir_authz.extra_root_count < 4u) {
                rosie_strlcpy(dir_authz.extra_allowed_roots[dir_authz.extra_root_count++],
                              dir_path, sizeof(dir_authz.extra_allowed_roots[0]));
            }
            RosieActionReq areq;
            RosieActionRes ares;
            memset(&areq, 0, sizeof(areq));
            memset(&ares, 0, sizeof(ares));
            rosie_strlcpy(areq.verb, "os.open_file", sizeof(areq.verb));
            rosie_strlcpy(areq.arg1, dir_path, sizeof(areq.arg1));
            bool ok = rosie_action_bus_dispatch(&la->action_bus, &dir_authz, &areq, &ares);
            if (!ok) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Klasör açılamadı." : "I couldn't open that folder.",
                              sizeof(reply_out->say));
            } else if (!reply_out->say[0]) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Klasörü açıyorum." : "Opening that folder now.",
                              sizeof(reply_out->say));
            }
        } else if (strncmp(op, "app:", 4) == 0) {
            const char *app_nm = op + 4;
            while (*app_nm == ' ') app_nm++;
            RosieOsActionResult ores;
            bool ok = rosie_os_launch_app(&la->os_actions, &tout->authz, app_nm, &ores);
            (void)rosie_audit_append(la->action_bus.audit_path, &tout->authz,
                                     "os.launch_app", app_nm, ores.authz,
                                     ok ? ores.resolved_target : ores.error);
            if (ores.authz != ROSIE_AUTHZ_ALLOW) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Uygulama başlatmak için sahip profili gerekiyor."
                                    : "Only the owner profile can launch desktop applications.",
                              sizeof(reply_out->say));
            } else if (!ok) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Bu uygulamayı doğrudan başlatamadım."
                                    : "I couldn't launch that application directly.",
                              sizeof(reply_out->say));
            } else if (!reply_out->say[0]) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Uygulamayı açıyorum." : "Launching that app now.",
                              sizeof(reply_out->say));
            }
        } else if (strncmp(op, "sys:", 4) == 0 || strncmp(op, "sys.", 4) == 0 ||
                   strncmp(op, "workspace:", 10) == 0 || strncmp(op, "workspace|", 10) == 0 ||
                   os_op_is_sys_shorthand(op)) {
            char spec[256];
            if (strncmp(op, "workspace:", 10) == 0 || strncmp(op, "workspace|", 10) == 0) {
                const char *ws_arg = op + 10;
                while (*ws_arg == ' ') ws_arg++;
                snprintf(spec, sizeof(spec), "sys.win.workspace|%s", ws_arg);
            } else if (strncmp(op, "sys:", 4) == 0) {
                const char *rest = op + 4;
                while (*rest == ' ') rest++;
                if (strncmp(rest, "sys.", 4) == 0) {
                    rosie_strlcpy(spec, rest, sizeof(spec));
                } else {
                    snprintf(spec, sizeof(spec), "sys.%s", rest);
                }
            } else if (strncmp(op, "sys.", 4) == 0) {
                rosie_strlcpy(spec, op, sizeof(spec));
            } else {
                snprintf(spec, sizeof(spec), "sys.%s", op);
            }
            rosie_str_trim_inplace(spec);
            char *p1 = strchr(spec, '|');
            if (!p1) p1 = strchr(spec, ':');
            if (!p1) p1 = strchr(spec, ' ');
            char *p2 = NULL;
            if (p1) {
                char delim = *p1;
                *p1++ = '\0';
                while (*p1 == ' ') p1++;
                if (delim == '|') {
                    p2 = strchr(p1, '|');
                    if (p2) *p2++ = '\0';
                }
            }
            RosieActionReq areq;
            RosieActionRes ares;
            memset(&areq, 0, sizeof(areq));
            memset(&ares, 0, sizeof(ares));
            rosie_strlcpy(areq.verb, spec, sizeof(areq.verb));
            if (p1 && *p1) rosie_strlcpy(areq.arg1, p1, sizeof(areq.arg1));
            if (p2 && *p2) rosie_strlcpy(areq.arg2, p2, sizeof(areq.arg2));
            bool ok = rosie_action_bus_dispatch(&la->action_bus, &tout->authz, &areq, &ares);
            if (ares.authz == ROSIE_AUTHZ_NEEDS_TIER2) {
                rosie_strlcpy(reply_out->say,
                              is_tr ? "Bu sistem işlemi için açık onay gerekiyor."
                                    : "That system action requires explicit confirmation before I run it.",
                              sizeof(reply_out->say));
            } else if (ares.authz == ROSIE_AUTHZ_DENY) {
                rosie_strlcpy(reply_out->say,
                              ares.error[0] ? ares.error
                                            : (is_tr ? "Bu sistem işlemi için sahip profili gerekiyor."
                                                     : "That system action is not permitted for the active profile."),
                              sizeof(reply_out->say));
            } else if (!ok) {
                /* Automatic desktop-agent fallback when an OS verb needs live GUI/terminal interaction
                 * (e.g., typing into an open terminal), and NEVER leak raw internal error codes aloud! */
                if ((ares.needs_vision_fallback ||
                     (ares.error[0] && strstr(ares.error, "unknown sys.* verb") != NULL)) &&
                    user_utterance && *user_utterance &&
                    (tout->authz.caps_mask & ROSIE_CAP_DESKTOP_ACT) != 0u) {
                    fprintf(stderr, "rosie-chat: os_op '%s' unavailable (%s) — promoting to desktop agent task\n",
                            areq.verb, ares.error[0] ? ares.error : "fallback");
                    fflush(stderr);
                    rosie_strlcpy(reply_out->task, user_utterance, sizeof(reply_out->task));
                    if (!reply_out->say[0]) {
                        rosie_strlcpy(reply_out->say,
                                      is_tr ? "Bunu masaüstünde doğrudan yapıyorum."
                                            : "On it — handling that on your desktop now.",
                                      sizeof(reply_out->say));
                    }
                } else {
                    rosie_strlcpy(reply_out->say,
                                  is_tr ? "Bu sistem komutu şu an çalıştırılamadı."
                                        : "I couldn't run that system command directly.",
                                  sizeof(reply_out->say));
                }
            } else if (ares.output[0]) {
                rosie_strlcpy(reply_out->say, ares.output, sizeof(reply_out->say));
            }
        } else {
            /* Anti-Lying Guard: NEVER leave optimistic "Switching..." speech intact when os_op was unrecognized! */
            fprintf(stderr, "rosie-chat: unrecognized os_op='%s' — refused silent drop\n", op);
            fflush(stderr);
            rosie_strlcpy(reply_out->say,
                          is_tr ? "Bu sistem komutunu çalıştıramadım."
                                : "I couldn't run that system action.",
                          sizeof(reply_out->say));
        }
        return;
    }

    /* 5. "iot": <device_name>|<turn_on|turn_off|toggle|lock|unlock> */
    if (reply_out->iot_op[0]) {
        char buf[160];
        rosie_strlcpy(buf, reply_out->iot_op, sizeof(buf));
        rosie_str_trim_inplace(buf);
        reply_out->task[0] = '\0';
        reply_out->streamed_spoken_len = 0u;

        char dev_q[128] = "";
        char act[32]    = "toggle";
        char *bar = strchr(buf, '|');
        if (bar) {
            *bar = '\0';
            rosie_strlcpy(dev_q, buf, sizeof(dev_q));
            rosie_strlcpy(act, bar + 1, sizeof(act));
        } else {
            rosie_strlcpy(dev_q, buf, sizeof(dev_q));
        }
        rosie_str_trim_inplace(dev_q);
        rosie_str_trim_inplace(act);
        if (!act[0]) rosie_strlcpy(act, "toggle", sizeof(act));

        RosieActionReq areq;
        RosieActionRes ares;
        memset(&areq, 0, sizeof(areq));
        memset(&ares, 0, sizeof(ares));
        rosie_strlcpy(areq.verb, "iot.execute", sizeof(areq.verb));
        rosie_strlcpy(areq.arg1, dev_q, sizeof(areq.arg1));
        rosie_strlcpy(areq.arg2, act, sizeof(areq.arg2));

        pthread_mutex_lock(&la->iot_mu);
        (void)agent_iot_reload_if_changed(&la->iot_hub, &la->iot_rt);
        bool iot_enabled = la->iot_hub.enabled;
        bool ok = rosie_action_bus_dispatch(&la->action_bus, &tout->authz, &areq, &ares);
        pthread_mutex_unlock(&la->iot_mu);

        if (!iot_enabled) {
            rosie_strlcpy(reply_out->say,
                          is_tr ? "Akıllı ev entegrasyonu henüz yapılandırılmamış."
                                : "Smart home control is not configured yet. You can set it up in Rosie Settings.",
                          sizeof(reply_out->say));
        } else if (ares.authz == ROSIE_AUTHZ_NEEDS_TIER2) {
            rosie_strlcpy(reply_out->say,
                          is_tr ? "Kilit ve alarm işlemleri için ek güvenlik onayı gerekiyor."
                                : "Locks and alarms require Tier-2 owner confirmation before executing.",
                          sizeof(reply_out->say));
        } else if (ares.authz == ROSIE_AUTHZ_DENY) {
            rosie_strlcpy(reply_out->say,
                          is_tr ? "Bu akıllı ev cihazını kontrol etme yetkin yok."
                                : "Your current profile does not have permission to control that smart home device.",
                          sizeof(reply_out->say));
        } else if (!ok) {
            if (is_tr) {
                snprintf(reply_out->say, sizeof(reply_out->say),
                         "Akıllı ev komutu çalıştırılamadı: %s.",
                         ares.error[0] ? ares.error : "cihaz bulunamadı");
            } else {
                snprintf(reply_out->say, sizeof(reply_out->say),
                         "I couldn't run that smart home command: %s.",
                         ares.error[0] ? ares.error : "device not found");
            }
        } else if (!reply_out->say[0]) {
            rosie_strlcpy(reply_out->say,
                          ares.output[0] ? ares.output : (is_tr ? "Tamamdır." : "Done."),
                          sizeof(reply_out->say));
        }
        return;
    }
}

static bool agent_chat_turn_impl(RosieLinuxAgent        *la,
                                 const char             *user_utterance,
                                 const char             *lang_ovr,
                                 const float            *pcm_opt,
                                 size_t                  n_pcm,
                                 float                   mic_rms,
                                 bool                    echo_bleed,
                                 bool                    headless_remote,
                                 RosieLinuxRemoteDeltaCb remote_delta_cb,
                                 void                   *remote_delta_ud,
                                 RosieChatReply         *reply_out,
                                 RosieTurnOutcome       *outcome_out_opt) {
    if (!la || !user_utterance || !*user_utterance || !reply_out) return false;
    memset(reply_out, 0, sizeof(*reply_out));
    if (outcome_out_opt) memset(outcome_out_opt, 0, sizeof(*outcome_out_opt));

    const uint64_t turn_cancel_gen = headless_remote
        ? UINT64_MAX
        : atomic_load_explicit(&la->chat_cancel_gen, memory_order_acquire);
    if (!headless_remote && agent_chat_turn_cancelled(la, turn_cancel_gen)) return false;

    /* Serialize turns cleanly so rapid voice + keyboard + remote inputs never interleave! */
    pthread_mutex_lock(&la->chat_turn_mu);
    if (!headless_remote && agent_chat_turn_cancelled(la, turn_cancel_gen)) {
        pthread_mutex_unlock(&la->chat_turn_mu);
        return false;
    }

    char task_status[512] = "";
    RosieAgentSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    rosie_linux_agent_get_snapshot(la, &snap);
    if (snap.state == ROSIE_AGENT_RUNNING || snap.state == ROSIE_AGENT_WATCHING ||
        snap.state == ROSIE_AGENT_PAUSED  || snap.state == ROSIE_AGENT_ASKING   ||
        snap.state == ROSIE_AGENT_CONFIRMING) {
        if (snap.phase_total > 1u) {
            snprintf(task_status, sizeof(task_status), "%s (Phase %u/%u: %.64s): %.140s",
                     rosie_agent_state_name(snap.state),
                     snap.phase_idx, snap.phase_total,
                     snap.phase_title[0] ? snap.phase_title : snap.goal,
                     snap.status_line[0] ? snap.status_line : snap.goal);
        } else {
            snprintf(task_status, sizeof(task_status), "%s: %.180s",
                     rosie_agent_state_name(snap.state),
                     snap.status_line[0] ? snap.status_line : snap.goal);
        }
    } else if (la->queue_path[0]) {
        RosieTaskQueue saved_q;
        if (rosie_cu_queue_load(&saved_q, la->queue_path) && rosie_cu_queue_has_remaining(&saved_q)) {
            snprintf(task_status, sizeof(task_status),
                     "saved_queue_paused (%u/%u done, resumable): %.140s",
                     saved_q.phases_completed, saved_q.n_tasks, saved_q.mission_goal);
        }
    }
    /* Append live agent perception (last LOOK/READ + latest step) so follow-ups answer in 0 ms! */
    {
        char ag_perc[220] = "";
        if (la->agent && rosie_agent_get_last_perception(la->agent, ag_perc, sizeof(ag_perc)) && ag_perc[0]) {
            size_t cur_len = strlen(task_status);
            snprintf(task_status + cur_len, sizeof(task_status) - cur_len, "%s%.200s",
                     cur_len > 0u ? " | " : "idle | ", ag_perc);
        }
    }

    char cfg_lang[16] = "en";
    pthread_mutex_lock(&la->cfg_mu);
    if (la->cfg.primary_language && la->cfg.primary_language[0]) {
        rosie_strlcpy(cfg_lang, la->cfg.primary_language, sizeof(cfg_lang));
    }
    RosieLinuxMeetingActiveFn mtg_active = la->meeting_active_fn;
    RosieLinuxMeetingHostCb   mtg_cb     = la->meeting_action_cb;
    void                     *mtg_ud     = la->meeting_host_ud;
    pthread_mutex_unlock(&la->cfg_mu);

    bool meeting_live = (mtg_active && mtg_active(mtg_ud));

    /* Milestone 64–67: Live Identity, Biometric Speaker Verification, Idle-Lock & Output Policy FSM (C-06).
     * NEVER auto-reseed `session_owner = "You"` here so idle lock, screen lock, panic lock, and
     * revocation all fail closed cleanly! */
    RosieTurnOutcome tout;
    memset(&tout, 0, sizeof(tout));
    bool auto_hushed = false;
    if (la->bus_ready) {
        VoxWindowContext hctx = {0};
        vox_compositor_query_active(&hctx);

        int64_t now_ms = rosie_time_monotonic_us() / 1000LL;
        time_t now_t = time(NULL);
        struct tm lt;
        int local_hour = (localtime_r(&now_t, &lt) != NULL) ? lt.tm_hour : 12;

        RosieSpkIdResult spk_res;
        memset(&spk_res, 0, sizeof(spk_res));
        bool have_spk = false;

        pthread_mutex_lock(&la->identity_mu);
        if (la->privacy_auto_hush_enabled) {
            auto_hushed = rosie_privacy_update_window(&la->identity.privacy, hctx.app_class, hctx.title);
        } else {
            la->identity.privacy.auto_hushed    = false;
            la->identity.privacy.hush_reason[0] = '\0';
            auto_hushed = false;
        }
        if (meeting_live) {
            rosie_identity_set_meeting_active(&la->identity, true);
        }
        agent_reload_spk_vault_locked(la);
        if (pcm_opt && n_pcm > 0u) {
            if (!la->spk_enc) {
                la->spk_enc = rosie_spk_encoder_new(NULL);
            }
            (void)rosie_spk_identify_pcm_ex(la->spk_enc, &la->spk_vault, pcm_opt, n_pcm,
                                            rosie_spk_antispoof_heuristic, NULL, &spk_res);
            have_spk = true;
        } else if (headless_remote && la->pending_remote_spk_valid &&
                   now_ms >= la->pending_remote_spk_ts_ms &&
                   (now_ms - la->pending_remote_spk_ts_ms) <= 10000LL) {
            spk_res = la->pending_remote_spk;
            la->pending_remote_spk_valid = false;
            have_spk = true;
        }

        RosieTurnInput tin;
        memset(&tin, 0, sizeof(tin));
        tin.spk            = have_spk ? &spk_res : NULL;
        tin.utterance_text = user_utterance;
        tin.echo_bleed     = echo_bleed;
        tin.mic_rms        = mic_rms;
        tin.local_hour     = local_hour;
        tin.now_ms         = now_ms;
        rosie_identity_eval_turn(&la->identity, &tin, &tout);
        if (have_spk) {
            fprintf(stderr, "rosie-chat: voice-id spk='%s' role=%s tier=%d sim=%.2f anc=%.2f dur=%.1fs -> eff=%s\n",
                    spk_res.name[0] ? spk_res.name : "none",
                    rosie_role_name(spk_res.role), (int)spk_res.tier,
                    (double)spk_res.sim, (double)spk_res.anchor_sim, (double)spk_res.duration_s,
                    rosie_role_name(tout.effective_role));
            fflush(stderr);
        }
        la->last_outcome     = tout;
        la->has_last_outcome = true;
        RosieLinuxPrivacyPolicyCb pol_cb = la->policy_cb;
        void                     *pol_ud = la->policy_cb_ud;
        pthread_mutex_unlock(&la->identity_mu);

        vox_compositor_clear(&hctx);
        if (outcome_out_opt) *outcome_out_opt = tout;
        if (pol_cb && !headless_remote) pol_cb(&tout, pol_ud);

        if (tout.bleed_or_playback_ignored) {
            if (!headless_remote) rosie_linux_agent_chat_set_phase(la, ROSIE_CHAT_PHASE_LISTENING);
            pthread_mutex_unlock(&la->chat_turn_mu);
            return false;
        }
    }

    bool suppress_disk = (la->bus_ready && (tout.authz.incognito || auto_hushed));
    bool silent_tts    = headless_remote ||
                         (la->bus_ready && (tout.tts_text_only || tout.prefer_silent_display ||
                                            tout.tts_gain <= 0.001f));
    bool allow_desktop = (!la->bus_ready) || ((tout.authz.caps_mask & ROSIE_CAP_DESKTOP_ACT) != 0u);
    bool allow_wf      = (!la->bus_ready) || ((tout.authz.caps_mask & ROSIE_CAP_WORKFLOW) != 0u);

    if (!headless_remote && agent_chat_turn_cancelled(la, turn_cancel_gen)) {
        pthread_mutex_unlock(&la->chat_turn_mu);
        return false;
    }

    RosieChatSession *sess = headless_remote ? &la->remote_chat : &la->chat;
    char cur_lang[16] = "en";
    pthread_mutex_lock(&la->chat_mu);
    if (!headless_remote && agent_chat_turn_cancelled(la, turn_cancel_gen)) {
        pthread_mutex_unlock(&la->chat_mu);
        pthread_mutex_unlock(&la->chat_turn_mu);
        return false;
    }
    if (!rosie_chat_is_active(sess)) {
        const char *init_lang = (lang_ovr && *lang_ovr) ? lang_ovr
                              : (tout.preferred_lang[0] ? tout.preferred_lang : cfg_lang);
        rosie_chat_resume_or_start(sess, init_lang, 900u);
        if (!headless_remote && la->paths.chat_state) {
            agent_write_atomic_private(la->paths.chat_state, "active");
        }
    }
    rosie_strlcpy(cur_lang,
                  (lang_ovr && *lang_ovr) ? lang_ovr
                  : (tout.preferred_lang[0] ? tout.preferred_lang
                                            : (sess->last_lang[0] ? sess->last_lang : "en")),
                  sizeof(cur_lang));
    rosie_chat_append(sess, ROSIE_CHAT_ROLE_USER, user_utterance);
    rosie_chat_set_phase(sess, ROSIE_CHAT_PHASE_THINKING);
    if (!headless_remote) emit_chat_snapshot_locked(la);
    pthread_mutex_unlock(&la->chat_mu);

    bool ok = false;
    bool pre_routed_micro = false;
    bool pre_routed_wf = false;

    /* Milestone 60: Language-agnostic Live Meeting Voice Control via unified `rosie_intent_meeting_schema()`.
     * Active ONLY while a meeting is live, so normal chat has 0 overhead when idle. */
    if (meeting_live && mtg_cb) {
        const RosieIntentSchema *mschema = rosie_intent_meeting_schema();
        char msys[1536], musr[768], mraw[384];
        rosie_intent_build_system_prompt(mschema, msys, sizeof(msys));
        rosie_intent_build_user_prompt("A live meeting is currently recording.", cur_lang,
                                       user_utterance, musr, sizeof(musr));
        if (lx_ask_text_only(la, msys, musr, 128, mraw, sizeof(mraw))) {
            RosieIntentResult mres;
            if (rosie_intent_parse_json(mschema, mraw, &mres) &&
                mres.action_id != ROSIE_MEET_INTENT_NONE &&
                mres.action_id != ROSIE_MEET_INTENT_CHAT) {
                char cb_say[512] = "";
                if (mtg_cb(mres.action_id, mres.arg, cb_say, sizeof(cb_say), mtg_ud)) {
                    const char *spoken = cb_say[0] ? cb_say : (mres.say[0] ? mres.say : "Done.");
                    rosie_strlcpy(reply_out->say, spoken, sizeof(reply_out->say));
                    ok = true;
                    pre_routed_wf = true;
                }
            }
        }
    }

    /* Fast deterministic 0-step Voice Workflow Studio & deterministic workflow pre-router */
    if (!ok && allow_wf && wf_try_chat_preroute(la, user_utterance, cur_lang, reply_out)) {
        ok = true;
        pre_routed_wf = true;
    }
    /* Fast deterministic 0-step micro-tool pre-router (<30ms, zero LLM/agent overhead) */
    if (!ok) {
        char det_mt[32] = "";
        if (rosie_chat_detect_micro_tool(user_utterance, det_mt, sizeof(det_mt))) {
            char mt_say[512] = "";
            if (execute_chat_micro_tool(la, det_mt, cur_lang, mt_say, sizeof(mt_say))) {
                rosie_strlcpy(reply_out->say, mt_say[0] ? mt_say : "Done.", sizeof(reply_out->say));
                rosie_strlcpy(reply_out->micro_tool, det_mt, sizeof(reply_out->micro_tool));
                ok = true;
                pre_routed_micro = true;
            }
        }
    }
    /* Milestone 65–67: Unified RosieActionBus Fast-Path dispatch (<50 ms, 0 Vision, full RBAC + audit!)
     * NOTE: Retrieval routes (`vault.search` / `chat.search`) NEVER bypass the LLM or dump raw
     * markdown/code into `reply_out->say` — their excerpts are captured in `fast_rag_ctx` and
     * synthesized by the chat LLM into 2–4 clean spoken sentences! */
    char fast_rag_ctx[2048] = "";
    bool fast_rag_is_vault  = false;
    bool fast_rag_is_chat   = false;
    if (!ok && la->bus_ready && !agent_chat_turn_cancelled(la, turn_cancel_gen)) {
        pthread_mutex_lock(&la->iot_mu);
        (void)agent_iot_reload_if_changed(&la->iot_hub, &la->iot_rt);
        RosieRouteDecision route;
        rosie_action_bus_route(&la->action_bus, user_utterance, &route);
        if (route.kind == ROSIE_ROUTE_FAST_PATH && route.verb[0]) {
            bool is_vault_rag = rosie_str_ieq(route.verb, "vault.search");
            bool is_chat_rag  = rosie_str_ieq(route.verb, "chat.search");
            bool is_rag_route = (is_vault_rag || is_chat_rag);
            if (!is_rag_route || !suppress_disk) {
                RosieActionReq areq;
                memset(&areq, 0, sizeof(areq));
                rosie_strlcpy(areq.verb, route.verb, sizeof(areq.verb));
                rosie_strlcpy(areq.arg1, route.arg1, sizeof(areq.arg1));
                rosie_strlcpy(areq.arg2, route.arg2, sizeof(areq.arg2));
                RosieActionRes ares;
                memset(&ares, 0, sizeof(ares));
                if (rosie_action_bus_dispatch(&la->action_bus, &tout.authz, &areq, &ares) &&
                    ares.ok && ares.output[0]) {
                    if (is_rag_route) {
                        rosie_strlcpy(fast_rag_ctx, ares.output, sizeof(fast_rag_ctx));
                        fast_rag_is_vault = is_vault_rag;
                        fast_rag_is_chat  = is_chat_rag;
                    } else {
                        rosie_strlcpy(reply_out->say, ares.output, sizeof(reply_out->say));
                        ok = true;
                        pre_routed_micro = true;
                    }
                }
            }
        }
        pthread_mutex_unlock(&la->iot_mu);
    }
    /* Prefer first-class VWP1 Remote Chat RPC when thin-client is connected to a chat-capable host */
    if (!ok && !agent_chat_turn_cancelled(la, turn_cancel_gen)) {
        RosieRemoteClient *rcli = agent_ref_remote(la);
        if (rcli) {
            if (rosie_remote_get_caps(rcli) & VWP_CAP_CHAT) {
                ok = rosie_remote_chat_turn(rcli, cur_lang, user_utterance, reply_out, 30000);
            }
            rosie_remote_unref(rcli);
        }
    }

    if (!ok && !agent_chat_turn_cancelled(la, turn_cancel_gen)) {
        char desktop_ctx[1024] = "";
        build_chat_desktop_context(la, user_utterance, desktop_ctx, sizeof(desktop_ctx));
        const char *dctx_opt = desktop_ctx[0] ? desktop_ctx : NULL;

        char user_mem_buf[3584] = "";
        /* Strictly gate personal memory, Meeting Vault RAG, and Drop-Vault RAG on !incognito && !auto_hushed! */
        if (!suppress_disk) {
            if (!la->bus_ready || (tout.authz.caps_mask & ROSIE_CAP_MEMORY_PRIVATE)) {
                pthread_mutex_lock(&la->user_mem_mu);
                (void)rosie_usermem_format_prompt(&la->user_mem, user_mem_buf, 480u);
                pthread_mutex_unlock(&la->user_mem_mu);
            }
            if (la->bus_ready) {
                char scoped_mem[512] = "";
                if (rosie_chat_store_mem_format_prompt(&la->chat_store, &tout.authz,
                                                       scoped_mem, sizeof(scoped_mem)) > 0u) {
                    size_t ulen = strlen(user_mem_buf);
                    if (ulen + 2u < sizeof(user_mem_buf)) {
                        snprintf(user_mem_buf + ulen, sizeof(user_mem_buf) - ulen, "%s%s",
                                 ulen > 0u ? "\n\n" : "", scoped_mem);
                    }
                }
            }

            /* 3-Layer Personal Memory & Knowledge Graph from unified SQLite */
            if (la->db_ready) {
                char sq_mem[640] = "";
                if (rosie_memdb_format_prompt(&la->db, &tout.authz, user_utterance,
                                              sq_mem, sizeof(sq_mem)) > 0u) {
                    size_t ulen = strlen(user_mem_buf);
                    if (ulen + 2u < sizeof(user_mem_buf)) {
                        snprintf(user_mem_buf + ulen, sizeof(user_mem_buf) - ulen, "%s%s",
                                 ulen > 0u ? "\n\n" : "", sq_mem);
                    }
                }
            }

            /* Milestone 60 + Unified SQLite FTS5 Cross-Meeting RAG (gated on !incognito & files cap!) */
            if (!la->bus_ready || (tout.authz.caps_mask & ROSIE_CAP_FILES_PRIVATE)) {
                char mtg_rag[1480] = "";
                size_t mlen = 0u;
                if (la->db_ready) {
                    mlen = rosie_meeting_db_search_rag(&la->db, user_utterance, mtg_rag, sizeof(mtg_rag));
                }
                if (mlen == 0u) {
                    VoxConfig cfg_snap;
                    agent_clone_config(la, &cfg_snap);
                    char *vdir = rosie_meeting_vault_dir(&cfg_snap);
                    vox_config_clear(&cfg_snap);
                    if (vdir) {
                        mlen = agent_vault_cache_meeting_rag(&la->vault_cache, vdir, user_utterance,
                                                             mtg_rag, sizeof(mtg_rag));
                        free(vdir);
                    }
                }
                if (mlen > 0u) {
                    size_t ulen = strlen(user_mem_buf);
                    if (ulen + 2u < sizeof(user_mem_buf)) {
                        snprintf(user_mem_buf + ulen, sizeof(user_mem_buf) - ulen, "%s%s",
                                 ulen > 0u ? "\n\n" : "", mtg_rag);
                    }
                }
            }

            /* Inject fast-path vault.search / chat.search excerpts for grounded conversational synthesis! */
            if (fast_rag_ctx[0]) {
                size_t ulen = strlen(user_mem_buf);
                if (ulen + 4u < sizeof(user_mem_buf)) {
                    const char *hdr = fast_rag_is_chat
                        ? "PAST_CHAT_CONTEXT (summarize naturally in 2-4 clean spoken sentences; never read raw code/markdown aloud):\n"
                        : "RETRIEVED_VAULT_NOTES (answer naturally in 2-4 clean spoken sentences; NEVER read raw code, syntax, or markdown aloud):\n";
                    snprintf(user_mem_buf + ulen, sizeof(user_mem_buf) - ulen, "%s%s%s",
                             ulen > 0u ? "\n\n" : "", hdr, fast_rag_ctx);
                }
            }

            /* Milestone 65/76 + SQLite Drop-Vault FTS5 RAG (hard path-jail authz + opt-in AES-256-GCM) */
            if (la->bus_ready && (!fast_rag_is_vault || !fast_rag_ctx[0])) {
                char vrag[1280] = "";
                size_t vlen = 0u;
                if (la->vault_store_ready) {
                    vlen = rosie_vault_format_rag_context(&la->vault_store, &tout.authz, &la->embedder,
                                                          user_utterance, "all", NULL,
                                                          vrag, sizeof(vrag));
                }
                if (vlen == 0u) {
                    const uint8_t *ek = la->has_enc_key ? la->enc_key : NULL;
                    vlen = agent_vault_cache_drop_rag(&la->vault_cache, &tout.authz, ek,
                                                      user_utterance, vrag, sizeof(vrag));
                    /* If BM25 got 0 hits on a generic vault/files question, supply authorized overview! */
                    if (vlen == 0u && fast_rag_is_vault) {
                        vlen = rosie_runtime_vault_search_or_overview(&tout.authz, ek, user_utterance,
                                                                      vrag, sizeof(vrag));
                    }
                }
                if (vlen > 0u) {
                    size_t ulen = strlen(user_mem_buf);
                    if (ulen + 2u < sizeof(user_mem_buf)) {
                        snprintf(user_mem_buf + ulen, sizeof(user_mem_buf) - ulen, "%s%s",
                                 ulen > 0u ? "\n\n" : "", vrag);
                    }
                }
            }
        }
        const char *umem_opt = user_mem_buf[0] ? user_mem_buf : NULL;

        char self_ctx_buf[1280] = "";
        agent_build_chat_self_ctx(la, &tout, cur_lang, self_ctx_buf, sizeof(self_ctx_buf));
        const char *self_opt = self_ctx_buf[0] ? self_ctx_buf : NULL;

        char *prompt = (char *)calloc(1u, 10240u);
        char *raw    = (char *)calloc(1u, 2048u);
        if (prompt && raw && (headless_remote || !agent_chat_turn_cancelled(la, turn_cancel_gen))) {
            pthread_mutex_lock(&la->chat_mu);
            RosieChatSession prior = *sess;
            if (prior.turn_count > 0u) prior.turn_count--;
            rosie_chat_build_prompt_ctx_ex(&prior, user_utterance, task_status, dctx_opt,
                                           umem_opt, self_opt, NULL, prompt, 10240u);
            pthread_mutex_unlock(&la->chat_mu);

            ChatStreamPushCtx sctx;
            memset(&sctx, 0, sizeof(sctx));
            sctx.la              = la;
            sctx.cancel_gen      = turn_cancel_gen;
            sctx.suppress_tts    = silent_tts;
            sctx.headless_remote = headless_remote;
            sctx.remote_delta_cb = remote_delta_cb;
            sctx.remote_delta_ud = remote_delta_ud;
            bool use_stream_cb = !headless_remote || (remote_delta_cb != NULL);
            ok = lx_decide_next_stream(la, rosie_chat_system_prompt(), prompt,
                                       use_stream_cb ? on_chat_stream_partial : NULL,
                                       use_stream_cb ? &sctx : NULL, raw, 2048u) &&
                 (headless_remote || !agent_chat_turn_cancelled(la, turn_cancel_gen)) &&
                 rosie_chat_parse_reply(raw, reply_out);

            if (ok && reply_out->task[0] &&
                (strncmp(reply_out->task, "read_screen", 11) == 0 ||
                 strncmp(reply_out->task, "look_cursor", 11) == 0 ||
                 strncmp(reply_out->task, "analyze_", 8) == 0 ||
                 strncmp(reply_out->task, "inspect_", 8) == 0)) {
                reply_out->task[0] = '\0';
                reply_out->look_cursor = true;
            }

            /* Screen & Pointer-Aware Vision Co-Pilot inside chat */
            ChatStreamPushCtx *final_sctx = &sctx;
            ChatStreamPushCtx  sctx2;
            memset(&sctx2, 0, sizeof(sctx2));
            if (ok && reply_out->look_cursor && !agent_chat_turn_cancelled(la, turn_cancel_gen)) {
                if (sctx.spoken_len > 0u) {
                    pthread_mutex_lock(&la->chat_mu);
                    RosieLinuxChatStreamTtsCb tcb = la->chat_stream_tts_cb;
                    void                     *tud = la->chat_stream_tts_ud;
                    pthread_mutex_unlock(&la->chat_mu);
                    if (tcb) tcb(NULL, tud);
                    sctx.spoken_len = 0u;
                }
                reply_out->task[0] = '\0';
                if (!headless_remote) rosie_linux_agent_chat_set_phase(la, ROSIE_CHAT_PHASE_LOOKING);
                char vis_ans[1200] = "";
                if ((headless_remote || !agent_chat_turn_cancelled(la, turn_cancel_gen)) &&
                    rosie_linux_agent_look_cursor(la, user_utterance, vis_ans, sizeof(vis_ans)) && vis_ans[0] &&
                    (headless_remote || !agent_chat_turn_cancelled(la, turn_cancel_gen))) {
                    if (!headless_remote) rosie_linux_agent_chat_set_phase(la, ROSIE_CHAT_PHASE_THINKING);
                    pthread_mutex_lock(&la->chat_mu);
                    prior = *sess;
                    if (prior.turn_count > 0u) prior.turn_count--;
                    rosie_chat_build_prompt_ctx_ex(&prior, user_utterance, task_status, dctx_opt,
                                                   umem_opt, self_opt, vis_ans, prompt, 8192u);
                    pthread_mutex_unlock(&la->chat_mu);
                    RosieChatReply vis_rep;
                    sctx2.la              = la;
                    sctx2.cancel_gen      = turn_cancel_gen;
                    sctx2.suppress_tts    = silent_tts;
                    sctx2.headless_remote = headless_remote;
                    sctx2.remote_delta_cb = remote_delta_cb;
                    sctx2.remote_delta_ud = remote_delta_ud;
                    final_sctx = &sctx2;
                    bool got_vis = lx_decide_next_stream(la, rosie_chat_system_prompt(), prompt,
                                                         use_stream_cb ? on_chat_stream_partial : NULL,
                                                         use_stream_cb ? &sctx2 : NULL, raw, 2048u) &&
                                   (headless_remote || !agent_chat_turn_cancelled(la, turn_cancel_gen)) &&
                                   rosie_chat_parse_reply(raw, &vis_rep);
                    if (got_vis && !rosie_chat_reply_is_look_filler(&vis_rep)) {
                        if (strncmp(vis_rep.task, "read_screen", 11) == 0 ||
                            strncmp(vis_rep.task, "look_cursor", 11) == 0 ||
                            strncmp(vis_rep.task, "analyze_", 8) == 0 ||
                            strncmp(vis_rep.task, "inspect_", 8) == 0) {
                            vis_rep.task[0] = '\0';
                        }
                        *reply_out = vis_rep;
                        reply_out->look_cursor = true;
                    } else {
                        if (sctx2.spoken_len > 0u) {
                            pthread_mutex_lock(&la->chat_mu);
                            RosieLinuxChatStreamTtsCb tcb = la->chat_stream_tts_cb;
                            void                     *tud = la->chat_stream_tts_ud;
                            pthread_mutex_unlock(&la->chat_mu);
                            if (tcb) tcb(NULL, tud);
                            sctx2.spoken_len = 0u;
                        }
                        memset(reply_out, 0, sizeof(*reply_out));
                        rosie_chat_sanitize_speech(vis_ans, reply_out->say, sizeof(reply_out->say));
                        reply_out->look_cursor = true;
                    }
                }
            }
            if (ok && final_sctx->spoken_len > 0u && final_sctx->spoken_prefix[0]) {
                size_t pfx_len = strlen(final_sctx->spoken_prefix);
                if (pfx_len <= strlen(reply_out->say) &&
                    strncmp(reply_out->say, final_sctx->spoken_prefix, pfx_len) == 0) {
                    reply_out->streamed_spoken_len = pfx_len;
                }
            }
        }
        free(prompt);
        free(raw);
    }

    if (!headless_remote && agent_chat_turn_cancelled(la, turn_cancel_gen)) {
        memset(reply_out, 0, sizeof(*reply_out));
        pthread_mutex_unlock(&la->chat_turn_mu);
        return false;
    }

    if (!ok) {
        if (!headless_remote) rosie_linux_agent_chat_set_phase(la, ROSIE_CHAT_PHASE_LISTENING);
        pthread_mutex_unlock(&la->chat_turn_mu);
        return false;
    }

    /* Cross-session durable user memory mutations (`remember` / `forget` + M76 deterministic
     * personal-fact/name capture) — strictly gated on `!incognito && !auto_hushed && ROSIE_CAP_MEMORY_PRIVATE`! */
    if (!suppress_disk && (!la->bus_ready || (tout.authz.caps_mask & ROSIE_CAP_MEMORY_PRIVATE))) {
        char fact_k[32] = "", fact_v[64] = "";
        bool has_fact = rosie_runtime_extract_personal_fact(user_utterance,
                                                            fact_k, sizeof(fact_k),
                                                            fact_v, sizeof(fact_v));
        if (has_fact || reply_out->remember[0] || reply_out->forget[0]) {
            pthread_mutex_lock(&la->user_mem_mu);
            bool mem_dirty = false;
            if (has_fact) {
                char fnote[112];
                snprintf(fnote, sizeof(fnote), "%s=%s", fact_k, fact_v);
                if (rosie_usermem_remember_note(&la->user_mem, fnote)) mem_dirty = true;
            }
            if (reply_out->remember[0] && rosie_usermem_remember_note(&la->user_mem, reply_out->remember)) {
                mem_dirty = true;
            }
            if (reply_out->forget[0] && rosie_usermem_forget(&la->user_mem, reply_out->forget) > 0u) {
                mem_dirty = true;
            }
            if (mem_dirty) (void)rosie_usermem_save(&la->user_mem);
            pthread_mutex_unlock(&la->user_mem_mu);

            if (la->bus_ready) {
                if (has_fact) {
                    (void)rosie_chat_store_mem_remember(&la->chat_store, &tout.authz,
                                                        ROSIE_SCOPE_PRIVATE, fact_k, fact_v);
                    if (la->db_ready) {
                        (void)rosie_memdb_upsert_fact(&la->db, &tout.authz, ROSIE_SCOPE_PRIVATE,
                                                      "fact", fact_k, fact_v, "chat", "live", false);
                    }
                }
                if (reply_out->remember[0]) {
                    (void)rosie_chat_store_mem_remember(&la->chat_store, &tout.authz,
                                                        ROSIE_SCOPE_PRIVATE, "note", reply_out->remember);
                    if (la->db_ready) {
                        (void)rosie_memdb_upsert_fact(&la->db, &tout.authz, ROSIE_SCOPE_PRIVATE,
                                                      "note", reply_out->remember, reply_out->remember,
                                                      "chat", "live", false);
                    }
                }
                if (reply_out->forget[0]) {
                    (void)rosie_chat_store_mem_forget(&la->chat_store, &tout.authz,
                                                      ROSIE_SCOPE_PRIVATE, reply_out->forget);
                    if (la->db_ready) {
                        (void)rosie_memdb_forget_fact(&la->db, &tout.authz, 0, reply_out->forget);
                    }
                }
            }
        }
    }

    /* First-class LLM "workflow" intent handoff (RBAC gated!) */
    if (!pre_routed_wf && allow_wf && reply_out->workflow_op[0]) {
        if (wf_handle_llm_op(la, reply_out->workflow_op, cur_lang, reply_out)) {
            reply_out->task[0] = '\0';
            reply_out->streamed_spoken_len = 0u;
        }
    }

    /* Instant 0-step micro-tools (<30ms, bypasses background desktop agent!) */
    if (!pre_routed_micro && reply_out->micro_tool[0]) {
        if (execute_chat_micro_tool(la, reply_out->micro_tool, cur_lang,
                                    reply_out->say, sizeof(reply_out->say))) {
            reply_out->task[0] = '\0';
            reply_out->streamed_spoken_len = 0u;
        }
    }

    /* M73: Self-aware structured intents (`privacy|profile|vault|os|iot`) via RosieActionBus + RBAC */
    if (!pre_routed_micro && !pre_routed_wf && la->bus_ready &&
        !agent_chat_turn_cancelled(la, turn_cancel_gen) &&
        (reply_out->privacy_op[0] || reply_out->profile_op[0] || reply_out->vault_op[0] ||
         reply_out->os_op[0] || reply_out->iot_op[0])) {
        agent_execute_chat_structured_intents(la, &tout, cur_lang, user_utterance,
                                              turn_cancel_gen, &suppress_disk, reply_out);
        if (outcome_out_opt) *outcome_out_opt = tout;
    }

    if (agent_chat_turn_cancelled(la, turn_cancel_gen)) {
        memset(reply_out, 0, sizeof(*reply_out));
        pthread_mutex_unlock(&la->chat_turn_mu);
        return false;
    }

    /* M79 Anti-Lying Gate: NEVER speak "I'm switching to workspace 2..." while silently dropping
     * `task`/`steer`/`queue_op` because desktop control was denied by RBAC/sandbox! */
    if (!allow_desktop && (reply_out->task[0] || reply_out->steer[0] || reply_out->queue_op[0])) {
        bool is_tr = (rosie_str_ieq(cur_lang, "tr") || strncmp(cur_lang, "tr-", 3) == 0);
        reply_out->task[0]     = '\0';
        reply_out->steer[0]    = '\0';
        reply_out->queue_op[0] = '\0';
        reply_out->streamed_spoken_len = 0u;
        if (tout.needs_cold_voice_confirm) {
            rosie_strlcpy(reply_out->say,
                          is_tr ? "Sesini tam doğrulayamadım, lütfen bilgisayar kontrolü için bir cümle daha söyle."
                                : "I couldn't fully verify your voice for desktop control. Please say a full sentence to confirm.",
                          sizeof(reply_out->say));
        } else {
            rosie_strlcpy(reply_out->say,
                          is_tr ? "Masaüstü kontrolü için sahip ses profili gerekiyor."
                                : "Desktop control requires the verified owner profile.",
                          sizeof(reply_out->say));
        }
    }

    /* Apply C-06 silent/whisper output policy so HUD displays caption silently without TTS! */
    if (silent_tts && reply_out->say[0]) {
        reply_out->streamed_spoken_len = strlen(reply_out->say);
    }

    /* Persist encrypted scoped chat turns when permitted (`!incognito && !auto_hushed`) (C-08). */
    if (la->bus_ready && !suppress_disk && (tout.authz.caps_mask & ROSIE_CAP_CHAT)) {
        char sess_id[64] = "";
        pthread_mutex_lock(&la->identity_mu);
        if (!la->active_chat_session_id[0] ||
            !rosie_str_ieq(la->active_chat_session_owner, tout.authz.identity_id)) {
            if (rosie_chat_store_create_session(&la->chat_store, &tout.authz,
                                                user_utterance, la->active_chat_session_id)) {
                rosie_strlcpy(la->active_chat_session_owner, tout.authz.identity_id,
                              sizeof(la->active_chat_session_owner));
            }
        }
        rosie_strlcpy(sess_id, la->active_chat_session_id, sizeof(sess_id));
        pthread_mutex_unlock(&la->identity_mu);
        if (sess_id[0]) {
            const char *spk_lbl = tout.turn_speaker[0] ? tout.turn_speaker : tout.authz.identity_id;
            (void)rosie_chat_store_append_msg(&la->chat_store, &tout.authz, sess_id,
                                              "user", spk_lbl, user_utterance, NULL);
            (void)rosie_chat_store_append_msg(&la->chat_store, &tout.authz, sess_id,
                                              "assistant", "Rosie", reply_out->say,
                                              reply_out->micro_tool[0] ? reply_out->micro_tool : NULL);
            if (la->db_ready) {
                (void)rosie_chatdb_index_msg(&la->db, &tout.authz, sess_id, user_utterance,
                                             "user", spk_lbl, user_utterance, NULL, 0);
                (void)rosie_chatdb_index_msg(&la->db, &tout.authz, sess_id, NULL,
                                             "assistant", "Rosie", reply_out->say,
                                             reply_out->micro_tool[0] ? reply_out->micro_tool : NULL, 0);
                (void)rosie_kg_extract_from_chat(&la->db, &tout.authz, sess_id,
                                                 user_utterance, reply_out->say, NULL, NULL, NULL);
            }
        }
    }

    pthread_mutex_lock(&la->chat_mu);
    if (!headless_remote && agent_chat_turn_cancelled(la, turn_cancel_gen)) {
        pthread_mutex_unlock(&la->chat_mu);
        memset(reply_out, 0, sizeof(*reply_out));
        pthread_mutex_unlock(&la->chat_turn_mu);
        return false;
    }
    rosie_chat_append(sess, ROSIE_CHAT_ROLE_ASSISTANT, reply_out->say);
    if (reply_out->end_chat) {
        rosie_chat_end(sess);
        if (!headless_remote && la->paths.chat_state) unlink(la->paths.chat_state);
    } else {
        rosie_chat_set_phase(sess, headless_remote ? ROSIE_CHAT_PHASE_LISTENING : ROSIE_CHAT_PHASE_SPEAKING);
    }
    if (!headless_remote) emit_chat_snapshot_locked(la);
    pthread_mutex_unlock(&la->chat_mu);

    /* Seamless background task handoff / fluent natural queue orchestration (RBAC gated!) */
    bool qop_handled = false;
    if (allow_desktop && reply_out->queue_op[0]) {
        RosieAgentSnapshot qsnap;
        memset(&qsnap, 0, sizeof(qsnap));
        if (la->agent) rosie_agent_get_snapshot(la->agent, &qsnap);
        bool task_live_or_paused =
            (qsnap.state == ROSIE_AGENT_RUNNING || qsnap.state == ROSIE_AGENT_WATCHING ||
             qsnap.state == ROSIE_AGENT_PAUSED  || qsnap.state == ROSIE_AGENT_ASKING ||
             qsnap.state == ROSIE_AGENT_CONFIRMING);
        if (!rosie_chat_user_allows_queue_op(user_utterance, reply_out->queue_op, task_live_or_paused)) {
            fprintf(stderr, "rosie-chat: blocked hallucinated queue_op='%s' (utterance len=%zu)\n",
                    reply_out->queue_op, user_utterance ? strlen(user_utterance) : 0u);
            fflush(stderr);
            reply_out->queue_op[0] = '\0';
        }
    }
    if (allow_desktop && reply_out->queue_op[0]) {
        const char *qop = reply_out->queue_op;
        if (rosie_str_ieq(qop, "add") && reply_out->steer[0]) {
            qop_handled = rosie_linux_agent_add_subtask(la, NULL, reply_out->steer);
        } else if (rosie_str_ieq(qop, "replan") && reply_out->steer[0]) {
            char rp_note[300];
            snprintf(rp_note, sizeof(rp_note), "Change the remaining plan to: %.240s", reply_out->steer);
            qop_handled = rosie_linux_agent_steer(la, rp_note);
        } else if (rosie_str_ieq(qop, "skip")) {
            qop_handled = rosie_linux_agent_skip_phase(la);
        } else if (rosie_str_ieq(qop, "retry")) {
            qop_handled = rosie_linux_agent_retry_phase(la);
        } else if (rosie_str_ieq(qop, "pause")) {
            rosie_linux_agent_pause(la);
            qop_handled = true;
        } else if (rosie_str_ieq(qop, "resume")) {
            rosie_linux_agent_resume(la);
            qop_handled = true;
        } else if (rosie_str_ieq(qop, "approve")) {
            qop_handled = rosie_linux_agent_approve(la);
        } else if (rosie_str_ieq(qop, "stop")) {
            rosie_linux_agent_stop(la);
            qop_handled = true;
        } else if (rosie_str_ieq(qop, "resume_queue")) {
            qop_handled = rosie_linux_agent_resume_queue(la);
        } else if (reply_out->steer[0]) {
            qop_handled = rosie_linux_agent_steer(la, reply_out->steer);
        }
    }
    if (allow_desktop && !qop_handled) {
        if (reply_out->steer[0] && rosie_linux_agent_steer(la, reply_out->steer)) {
            qop_handled = true;
        } else if (reply_out->task[0]) {
            if (!rosie_linux_agent_start(la, reply_out->task)) {
                RosieAgentState ast = rosie_linux_agent_get_state(la);
                if (ast == ROSIE_AGENT_RUNNING || ast == ROSIE_AGENT_WATCHING ||
                    ast == ROSIE_AGENT_PAUSED  || ast == ROSIE_AGENT_ASKING ||
                    ast == ROSIE_AGENT_CONFIRMING) {
                    if (rosie_linux_agent_add_subtask(la, NULL, reply_out->task)) {
                        fprintf(stderr, "rosie-chat: agent busy (%s) — queued follow-up task (len=%zu)\n",
                                rosie_agent_state_name(ast), strlen(reply_out->task));
                        fflush(stderr);
                    }
                }
            }
        } else if (reply_out->steer[0] && rosie_chat_should_promote_orphan_steer(reply_out->steer)) {
            fprintf(stderr, "rosie-chat: promoting orphan steer to new task (len=%zu)\n",
                    strlen(reply_out->steer));
            fflush(stderr);
            if (!rosie_linux_agent_start(la, reply_out->steer)) {
                (void)rosie_linux_agent_add_subtask(la, NULL, reply_out->steer);
            }
        }
    }

    pthread_mutex_unlock(&la->chat_turn_mu);
    return true;
}

bool rosie_linux_agent_chat_turn_ex(RosieLinuxAgent  *la,
                                    const char       *user_utterance,
                                    const float      *pcm_opt,
                                    size_t            n_pcm,
                                    float             mic_rms,
                                    bool              echo_bleed,
                                    RosieChatReply   *reply_out,
                                    RosieTurnOutcome *outcome_out_opt) {
    return agent_chat_turn_impl(la, user_utterance, NULL, pcm_opt, n_pcm, mic_rms, echo_bleed,
                                false, NULL, NULL, reply_out, outcome_out_opt);
}

bool rosie_linux_agent_chat_turn(RosieLinuxAgent *la, const char *user_utterance, RosieChatReply *reply_out) {
    return agent_chat_turn_impl(la, user_utterance, NULL, NULL, 0u, 0.0f, false, false, NULL, NULL, reply_out, NULL);
}

void rosie_linux_agent_remote_chat_start(RosieLinuxAgent *la, const char *lang) {
    if (!la) return;
    pthread_mutex_lock(&la->chat_mu);
    rosie_chat_start(&la->remote_chat, (lang && *lang) ? lang : "en");
    pthread_mutex_unlock(&la->chat_mu);
}

void rosie_linux_agent_remote_chat_end(RosieLinuxAgent *la) {
    if (!la) return;
    pthread_mutex_lock(&la->chat_mu);
    rosie_chat_end(&la->remote_chat);
    pthread_mutex_unlock(&la->chat_mu);
}

void rosie_linux_agent_remote_chat_get_snapshot(RosieLinuxAgent *la, RosieChatSnapshot *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!la) return;
    pthread_mutex_lock(&la->chat_mu);
    rosie_chat_get_snapshot(&la->remote_chat, out);
    pthread_mutex_unlock(&la->chat_mu);
}

bool rosie_linux_agent_chat_turn_remote(RosieLinuxAgent *la,
                                        const char      *user_utterance,
                                        const char      *lang_opt,
                                        RosieChatReply  *reply_out) {
    return agent_chat_turn_impl(la, user_utterance, lang_opt, NULL, 0u, 0.0f, false,
                                true, NULL, NULL, reply_out, NULL);
}

bool rosie_linux_agent_chat_turn_remote_stream(RosieLinuxAgent        *la,
                                               const char             *user_utterance,
                                               const char             *lang_opt,
                                               RosieLinuxRemoteDeltaCb on_delta,
                                               void                   *delta_ud,
                                               RosieChatReply         *reply_out) {
    return agent_chat_turn_impl(la, user_utterance, lang_opt, NULL, 0u, 0.0f, false,
                                true, on_delta, delta_ud, reply_out, NULL);
}

bool rosie_linux_agent_identify_remote_pcm(RosieLinuxAgent  *la,
                                           const float      *pcm_16k,
                                           size_t            n_samples,
                                           bool              is_owner_conn,
                                           bool              device_trusted_owner,
                                           bool              is_chat_session,
                                           const char       *device_name,
                                           VwpSpeakerCtxMsg *ctx_out_opt) {
    if (ctx_out_opt) memset(ctx_out_opt, 0, sizeof(*ctx_out_opt));
    if (!la || !la->bus_ready || !pcm_16k || n_samples < 16000u) return false;

    RosieSpkIdResult spk_res;
    memset(&spk_res, 0, sizeof(spk_res));
    int64_t now_ms = rosie_time_monotonic_us() / 1000LL;

    pthread_mutex_lock(&la->identity_mu);
    agent_reload_spk_vault_locked(la);
    if (!la->spk_enc) {
        la->spk_enc = rosie_spk_encoder_new(NULL);
    }
    if (la->spk_enc && la->spk_vault.count > 0u) {
        (void)rosie_spk_identify_pcm_ex(la->spk_enc, &la->spk_vault, pcm_16k, n_samples,
                                        rosie_spk_antispoof_heuristic, NULL, &spk_res);
    }

    /* Optional personal-device trust override: on an owner-authenticated personal tablet/phone
     * where the user explicitly enabled "Trust this device as Owner", promote weak/unknown mic
     * matches to the enrolled Owner without overriding a HIGH-confidence match of another person. */
    if (device_trusted_owner && is_owner_conn) {
        bool other_confirmed = (spk_res.tier == ROSIE_SPK_MATCH_HIGH &&
                                spk_res.role != ROSIE_ROLE_OWNER &&
                                spk_res.name[0] != '\0');
        if (!other_confirmed) {
            const RosieSpeakerProfile *own = rosie_spk_vault_find_owner(&la->spk_vault, NULL);
            rosie_strlcpy(spk_res.name, (own && own->name[0]) ? own->name : "You", sizeof(spk_res.name));
            spk_res.role            = ROSIE_ROLE_OWNER;
            spk_res.tier            = ROSIE_SPK_MATCH_HIGH;
            spk_res.spoof_suspected = false;
            spk_res.overlap         = false;
            if (spk_res.duration_s < 1.5f) spk_res.duration_s = 1.5f;
            if (own && own->preferred_lang[0]) {
                rosie_strlcpy(spk_res.preferred_lang, own->preferred_lang, sizeof(spk_res.preferred_lang));
            }
            if (own && own->tts_voice[0]) {
                rosie_strlcpy(spk_res.tts_voice, own->tts_voice, sizeof(spk_res.tts_voice));
            }
        }
    }

    fprintf(stderr,
            "rosie-remote: voice-id dev='%s' chat=%d trusted=%d spk='%s' role=%s tier=%d sim=%.2f anc=%.2f spoof=%d dur=%.1fs\n",
            (device_name && *device_name) ? device_name : "companion",
            is_chat_session ? 1 : 0,
            (device_trusted_owner && is_owner_conn) ? 1 : 0,
            spk_res.name[0] ? spk_res.name : "none",
            rosie_role_name(spk_res.role),
            (int)spk_res.tier,
            (double)spk_res.sim,
            (double)spk_res.anchor_sim,
            spk_res.spoof_suspected ? 1 : 0,
            (double)spk_res.duration_s);
    fflush(stderr);

    if (is_chat_session) {
        la->pending_remote_spk       = spk_res;
        la->pending_remote_spk_ts_ms = now_ms;
        la->pending_remote_spk_valid = true;
        if (ctx_out_opt) {
            bool matched = (spk_res.tier != ROSIE_SPK_MATCH_NONE && spk_res.name[0] != '\0' &&
                            !spk_res.spoof_suspected && !spk_res.overlap);
            RosieRole eff = matched ? spk_res.role : ROSIE_ROLE_SANDBOX;
            rosie_strlcpy(ctx_out_opt->speaker_name, matched ? spk_res.name : "",
                          sizeof(ctx_out_opt->speaker_name));
            ctx_out_opt->role = (uint8_t)eff;
            ctx_out_opt->halo = (uint8_t)rosie_privacy_get_halo(&la->identity.privacy, eff, false);
            rosie_strlcpy(ctx_out_opt->lang, spk_res.preferred_lang[0] ? spk_res.preferred_lang : "en",
                          sizeof(ctx_out_opt->lang));
        }
    } else {
        time_t now_t = time(NULL);
        struct tm lt;
        int local_hour = (localtime_r(&now_t, &lt) != NULL) ? lt.tm_hour : 12;
        RosieTurnInput tin;
        memset(&tin, 0, sizeof(tin));
        tin.spk        = &spk_res;
        tin.local_hour = local_hour;
        tin.now_ms     = now_ms;
        RosieTurnOutcome tout;
        rosie_identity_eval_turn(&la->identity, &tin, &tout);
        la->last_outcome     = tout;
        la->has_last_outcome = true;
        if (ctx_out_opt) {
            const char *sname = tout.turn_speaker[0] ? tout.turn_speaker : tout.authz.identity_id;
            rosie_strlcpy(ctx_out_opt->speaker_name,
                          (sname && strcmp(sname, "sandbox") != 0) ? sname : "",
                          sizeof(ctx_out_opt->speaker_name));
            ctx_out_opt->role          = (uint8_t)tout.effective_role;
            ctx_out_opt->halo          = (uint8_t)tout.halo;
            ctx_out_opt->is_co_speaker = tout.is_co_speaker;
            rosie_strlcpy(ctx_out_opt->lang, tout.preferred_lang[0] ? tout.preferred_lang : "en",
                          sizeof(ctx_out_opt->lang));
        }
    }
    pthread_mutex_unlock(&la->identity_mu);
    return true;
}

size_t rosie_linux_agent_enroll_speaker_pcm(RosieLinuxAgent  *la,
                                            const char       *profile_name,
                                            const float      *pcm_16k,
                                            size_t            n_samples,
                                            char             *detail_out,
                                            size_t            detail_cap,
                                            VwpSpeakerCtxMsg *ctx_out_opt) {
    if (detail_out && detail_cap > 0u) detail_out[0] = '\0';
    if (ctx_out_opt) memset(ctx_out_opt, 0, sizeof(*ctx_out_opt));
    if (!la || !profile_name || !*profile_name || !pcm_16k || n_samples < 16000u) {
        if (detail_out && detail_cap > 0u) {
            rosie_strlcpy(detail_out, "ERR:Speak clearly for 3 to 5 seconds", detail_cap);
        }
        return 0u;
    }

    pthread_mutex_lock(&la->identity_mu);
    agent_reload_spk_vault_locked(la);
    if (!la->spk_enc) {
        la->spk_enc = rosie_spk_encoder_new(NULL);
    }
    size_t enrolled = 0u;
    bool saved = false;
    if (la->spk_enc) {
        enrolled = rosie_spk_enroll_pcm(la->spk_enc, &la->spk_vault, profile_name, pcm_16k, n_samples);
        if (enrolled > 0u && la->spk_vault_path[0]) {
            saved = rosie_spk_vault_save(&la->spk_vault, la->spk_vault_path);
            if (saved) la->spk_vault_mtime_us = rosie_fs_mtime_us(la->spk_vault_path);
        }
    }
    const RosieSpeakerProfile *prof = rosie_spk_vault_find(&la->spk_vault, profile_name, NULL);
    uint32_t total_samples = prof ? prof->total_samples : 0u;
    uint32_t proto_count   = prof ? prof->n_protos : 0u;
    if (saved && prof && ctx_out_opt) {
        rosie_strlcpy(ctx_out_opt->speaker_name, prof->name, sizeof(ctx_out_opt->speaker_name));
        ctx_out_opt->role = (uint8_t)prof->role;
        ctx_out_opt->halo = (uint8_t)rosie_privacy_get_halo(&la->identity.privacy, prof->role, false);
        rosie_strlcpy(ctx_out_opt->lang, prof->preferred_lang[0] ? prof->preferred_lang : "en",
                      sizeof(ctx_out_opt->lang));
    }
    pthread_mutex_unlock(&la->identity_mu);

    fprintf(stderr, "rosie-remote: enroll profile='%s' added=%zu protos=%u total=%u saved=%d\n",
            profile_name, enrolled, proto_count, total_samples, saved ? 1 : 0);
    fflush(stderr);

    if (detail_out && detail_cap > 0u) {
        if (saved && enrolled > 0u) {
            snprintf(detail_out, detail_cap, "OK:%zu:%u", enrolled, total_samples);
        } else if (enrolled > 0u) {
            rosie_strlcpy(detail_out, "ERR:Failed to save voice profile", detail_cap);
        } else {
            rosie_strlcpy(detail_out, "ERR:Speak clearly for 3 to 5 seconds closer to the mic", detail_cap);
        }
    }
    return saved ? enrolled : 0u;
}

/* ---------- Milestone 82: Owner-Authenticated Companion Sync & Real-Data RPC ---------- */

static void rpc_json_kv_str(RosieStr *sb, bool *first, const char *key, const char *val) {
    if (!*first) rosie_str_append_char(sb, ',');
    *first = false;
    rosie_str_append_char(sb, '"');
    rosie_str_append(sb, key);
    rosie_str_append(sb, "\":\"");
    rosie_json_append_escaped(sb, val ? val : "");
    rosie_str_append_char(sb, '"');
}

static void rpc_json_kv_bool(RosieStr *sb, bool *first, const char *key, bool val) {
    if (!*first) rosie_str_append_char(sb, ',');
    *first = false;
    rosie_str_append_fmt(sb, "\"%s\":%s", key, val ? "true" : "false");
}

static void rpc_json_kv_int(RosieStr *sb, bool *first, const char *key, long long val) {
    if (!*first) rosie_str_append_char(sb, ',');
    *first = false;
    rosie_str_append_fmt(sb, "\"%s\":%lld", key, val);
}

static size_t rpc_split_pipes(const char *s, char parts[][256], size_t max_parts) {
    if (!s || max_parts == 0u) return 0u;
    size_t count = 0u;
    const char *p = s;
    while (count < max_parts) {
        const char *bar = strchr(p, '|');
        size_t len = bar ? (size_t)(bar - p) : strlen(p);
        if (len >= 256u) len = 255u;
        memcpy(parts[count], p, len);
        parts[count][len] = '\0';
        count++;
        if (!bar) break;
        p = bar + 1;
    }
    return count;
}

static void rpc_make_owner_authz(RosieLinuxAgent *la, RosieAuthzCtx *authz) {
    char *dd = rosie_user_data_dir();
    char *rd = dd ? rosie_fs_join(dd, "rosie") : NULL;
    char owner_id[64] = "owner";
    char *vpath = rosie_spk_vault_default_path();
    if (vpath) {
        RosieSpeakerVault sv;
        rosie_spk_vault_init(&sv);
        if (rosie_spk_vault_load(&sv, vpath)) {
            const RosieSpeakerProfile *op = rosie_spk_vault_find_owner(&sv, NULL);
            if (op && op->name[0]) {
                rosie_strlcpy(owner_id, op->name, sizeof(owner_id));
            }
        }
        rosie_spk_vault_clear(&sv);
        free(vpath);
    }
    rosie_authz_ctx_init(authz, owner_id, ROSIE_ROLE_OWNER, rd ? rd : "");
    free(rd);
    free(dd);
    authz->incognito = rosie_linux_agent_is_incognito(la);
}

static void rpc_build_sync_json(RosieLinuxAgent *la, char *out, size_t out_cap) {
    RosieStr sb;
    rosie_str_init(&sb, 4096u);
    rosie_str_append_char(&sb, '{');

    /* 1) Live Desktop Agent Snapshot */
    RosieAgentSnapshot asnap;
    rosie_linux_agent_get_snapshot(la, &asnap);
    rosie_str_append(&sb, "\"agent\":{");
    bool af = true;
    rpc_json_kv_int(&sb, &af, "state", (long long)asnap.state);
    rpc_json_kv_str(&sb, &af, "stateName", rosie_agent_state_name(asnap.state));
    rpc_json_kv_int(&sb, &af, "step", (long long)asnap.step);
    rpc_json_kv_int(&sb, &af, "maxSteps", (long long)asnap.max_steps);
    rpc_json_kv_str(&sb, &af, "channel", asnap.channel);
    rpc_json_kv_str(&sb, &af, "statusLine", asnap.status_line);
    rpc_json_kv_str(&sb, &af, "promptText", asnap.prompt_text);
    rpc_json_kv_str(&sb, &af, "lastNotice", asnap.last_notice);
    rosie_str_append_char(&sb, '}');

    /* 2) Real Desktop Workflows */
    rosie_str_append(&sb, ",\"workflows\":[");
    RosieWorkflowStore *wstore = (RosieWorkflowStore *)calloc(1u, sizeof(RosieWorkflowStore));
    if (wstore) {
        char *wdir = rosie_workflow_default_dir();
        if (wdir) {
            uint32_t nw = rosie_workflow_load_dir(wstore, wdir);
            for (uint32_t i = 0u; i < nw; i++) {
                const RosieWorkflow *w = &wstore->items[i];
                if (i > 0u) rosie_str_append_char(&sb, ',');
                rosie_str_append_char(&sb, '{');
                bool wf = true;
                rpc_json_kv_str(&sb, &wf, "slug", w->slug);
                rpc_json_kv_str(&sb, &wf, "name", w->name);
                rpc_json_kv_str(&sb, &wf, "description", w->description);
                rpc_json_kv_str(&sb, &wf, "lane", rosie_workflow_lane_name(w->lane));
                rpc_json_kv_str(&sb, &wf, "schedule", w->schedule);
                rpc_json_kv_bool(&sb, &wf, "enabled", w->enabled);
                rpc_json_kv_int(&sb, &wf, "stepsCount", (long long)w->n_steps);
                rosie_str_append_char(&sb, '}');
            }
            free(wdir);
        }
        free(wstore);
    }
    rosie_str_append_char(&sb, ']');

    /* 3) Real Smart Home (Simultaneous MQTT + Home Assistant) */
    RosieIotConfig icfg;
    rosie_iot_config_init(&icfg);
    (void)rosie_iot_config_load(NULL, &icfg);
    rosie_str_append(&sb, ",\"iot\":{");
    bool i_f = true;
    rpc_json_kv_bool(&sb, &i_f, "enabled", icfg.enabled);
    rpc_json_kv_bool(&sb, &i_f, "mqttEnabled", icfg.mqtt_enabled);
    rpc_json_kv_bool(&sb, &i_f, "haEnabled", icfg.ha_enabled);
    rpc_json_kv_str(&sb, &i_f, "mqttHost", icfg.mqtt_host);
    rpc_json_kv_int(&sb, &i_f, "mqttPort", (long long)icfg.mqtt_port);
    rpc_json_kv_str(&sb, &i_f, "haUrl", icfg.ha_url);
    rpc_json_kv_bool(&sb, &i_f, "hasHaToken", icfg.ha_token[0] != '\0');
    rpc_json_kv_str(&sb, &i_f, "defaultRoom", icfg.default_room);
    rosie_str_append(&sb, ",\"devices\":[");
    pthread_mutex_lock(&la->iot_mu);
    (void)agent_iot_reload_if_changed(&la->iot_hub, &la->iot_rt);
    for (size_t i = 0u; i < icfg.device_count; i++) {
        const RosieIotDevice *d = &icfg.devices[i];
        bool live_on = d->state_on;
        const char *live_str = d->state_str;
        for (size_t j = 0u; j < la->iot_hub.count; j++) {
            if (rosie_str_ieq(la->iot_hub.devices[j].id, d->id)) {
                live_on = la->iot_hub.devices[j].state_on;
                if (la->iot_hub.devices[j].state_str[0]) live_str = la->iot_hub.devices[j].state_str;
                break;
            }
        }
        if (i > 0u) rosie_str_append_char(&sb, ',');
        rosie_str_append_char(&sb, '{');
        bool df = true;
        rpc_json_kv_str(&sb, &df, "id", d->id);
        rpc_json_kv_str(&sb, &df, "name", d->name);
        rpc_json_kv_str(&sb, &df, "room", d->room);
        rpc_json_kv_str(&sb, &df, "kind", rosie_iot_dev_kind_name(d->kind));
        rpc_json_kv_bool(&sb, &df, "stateOn", live_on);
        rpc_json_kv_str(&sb, &df, "stateStr", live_str);
        rpc_json_kv_str(&sb, &df, "mqttTopic", d->mqtt_cmd_topic);
        rpc_json_kv_str(&sb, &df, "haEntity", d->ha_entity_id);
        rosie_str_append_char(&sb, '}');
    }
    pthread_mutex_unlock(&la->iot_mu);
    rosie_str_append(&sb, "]}");
    rosie_iot_config_clear(&icfg);

    /* 4) Real Voice Profiles (`speakers.json`) */
    rosie_str_append(&sb, ",\"profiles\":[");
    char active_spk[64] = "";
    pthread_mutex_lock(&la->identity_mu);
    agent_reload_spk_vault_locked(la);
    if (la->has_last_outcome && la->last_outcome.authz.identity_id[0]) {
        rosie_strlcpy(active_spk, la->last_outcome.authz.identity_id, sizeof(active_spk));
    } else {
        const RosieSpeakerProfile *ow = rosie_spk_vault_find_owner(&la->spk_vault, NULL);
        if (ow && ow->name[0]) rosie_strlcpy(active_spk, ow->name, sizeof(active_spk));
    }
    for (size_t i = 0u; i < la->spk_vault.count; i++) {
        const RosieSpeakerProfile *p = &la->spk_vault.items[i];
        if (i > 0u) rosie_str_append_char(&sb, ',');
        rosie_str_append_char(&sb, '{');
        bool pf = true;
        rpc_json_kv_str(&sb, &pf, "name", p->name);
        rpc_json_kv_str(&sb, &pf, "role", rosie_role_name(p->role));
        rpc_json_kv_int(&sb, &pf, "samples", (long long)p->total_samples);
        rpc_json_kv_str(&sb, &pf, "lang", p->preferred_lang[0] ? p->preferred_lang : "en");
        rpc_json_kv_str(&sb, &pf, "voice", p->tts_voice[0] ? p->tts_voice : "F1");
        rpc_json_kv_str(&sb, &pf, "backend", p->backend);
        rpc_json_kv_str(&sb, &pf, "agentPrompt", p->agent_prompt);
        rosie_str_append_char(&sb, '}');
    }
    pthread_mutex_unlock(&la->identity_mu);
    rosie_str_append_char(&sb, ']');
    rosie_str_append(&sb, ",\"activeSpeaker\":\"");
    rosie_json_append_escaped(&sb, active_spk);
    rosie_str_append_char(&sb, '"');

    /* 5) Real Desktop Settings Snapshot */
    VoxConfig csnap;
    agent_clone_config(la, &csnap);
    rosie_str_append(&sb, ",\"settings\":{");
    bool sf = true;
    rpc_json_kv_str(&sb, &sf, "lang", csnap.primary_language ? csnap.primary_language : "en");
    rpc_json_kv_str(&sb, &sf, "secondaryLang", csnap.secondary_language ? csnap.secondary_language : "tr");
    rpc_json_kv_str(&sb, &sf, "palette", vox_palette_name(csnap.palette));
    rpc_json_kv_str(&sb, &sf, "ttsVoice", csnap.tts_voice ? csnap.tts_voice : "F1");
    rpc_json_kv_int(&sb, &sf, "ttsSpeedX100", (long long)(csnap.tts_speed * 100.0 + 0.5));
    rpc_json_kv_bool(&sb, &sf, "incognito", rosie_linux_agent_is_incognito(la));
    rpc_json_kv_bool(&sb, &sf, "locked", rosie_linux_agent_is_locked(la));
    rpc_json_kv_bool(&sb, &sf, "wakeEnabled", csnap.wake_enabled);
    rpc_json_kv_bool(&sb, &sf, "vaultEncryptDefault", csnap.vault_encrypt_default);
    vox_config_clear(&csnap);
    rosie_str_append_char(&sb, '}');

    /* 6) Real Drop-Vault Overview + Server-Centric SQLite File Index */
    RosieAuthzCtx authz;
    rpc_make_owner_authz(la, &authz);
    char vbuf[8192] = "";
    const uint8_t *ek = la->has_enc_key ? la->enc_key : NULL;
    (void)rosie_runtime_vault_search_or_overview(&authz, ek, "", vbuf, sizeof(vbuf));
    rosie_str_append(&sb, ",\"vaultOverview\":\"");
    rosie_json_append_escaped(&sb, vbuf);
    rosie_str_append_char(&sb, '"');
    if (la->vault_store_ready) {
        char *vf_json = (char *)calloc(1u, 16384u);
        char *vt_json = (char *)calloc(1u, 4096u);
        if (vf_json) {
            (void)rosie_vault_format_files_json(&la->vault_store, &authz, "all", false, vf_json, 16384u);
            rosie_str_append(&sb, ",\"vaultFiles\":");
            rosie_str_append(&sb, vf_json);
            free(vf_json);
        }
        if (vt_json) {
            (void)rosie_vault_format_files_json(&la->vault_store, &authz, "all", true, vt_json, 4096u);
            rosie_str_append(&sb, ",\"vaultTrash\":");
            rosie_str_append(&sb, vt_json);
            free(vt_json);
        }
    }

    /* 7) Milestone 84: Pluggable Providers, Models, Adaptive Controls & Role Bindings (masked keys!) */
    pthread_mutex_lock(&la->infer_mu);
    (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
    rosie_str_append(&sb, ",\"modelRegistry\":");
    rosie_model_registry_to_public_json(&la->infer.reg, &sb);
    pthread_mutex_unlock(&la->infer_mu);

    /* 8) Full Meeting Assistant Suite (live state, vault catalog, cross-meeting tasks, templates) */
    pthread_mutex_lock(&la->cfg_mu);
    RosieLinuxMeetingSnapJsonCb msnap_cb = la->meeting_snap_cb;
    void *mcomp_ud = la->meeting_comp_ud;
    pthread_mutex_unlock(&la->cfg_mu);

    char msnap_buf[4096] = "{\"active\":false}";
    if (msnap_cb) {
        if (!msnap_cb(msnap_buf, sizeof(msnap_buf), mcomp_ud) || msnap_buf[0] != '{') {
            rosie_strlcpy(msnap_buf, "{\"active\":false}", sizeof(msnap_buf));
        }
    }
    rosie_str_append(&sb, ",\"meetingLive\":");
    rosie_str_append(&sb, msnap_buf);

    rosie_str_append(&sb, ",\"meetingTemplates\":[");
    size_t ntpl = rosie_meeting_builtin_template_count();
    for (size_t i = 0u; i < ntpl; i++) {
        if (i > 0u) rosie_str_append_char(&sb, ',');
        rosie_str_append_char(&sb, '{');
        bool tf = true;
        rpc_json_kv_str(&sb, &tf, "id", rosie_meeting_builtin_template_name(i));
        rpc_json_kv_str(&sb, &tf, "label", rosie_meeting_builtin_template_label(i));
        rosie_str_append_char(&sb, '}');
    }
    rosie_str_append_char(&sb, ']');

    VoxConfig mcfg;
    agent_clone_config(la, &mcfg);
    char *mvdir = rosie_meeting_vault_dir(&mcfg);
    vox_config_clear(&mcfg);

    rosie_str_append(&sb, ",\"meetings\":[");
    if (la->db_ready || mvdir) {
        uint32_t newly_imported = 0u;
        if (la->db_ready && mvdir) newly_imported = rosie_meeting_db_import_dir(&la->db, mvdir);
        RosieVec mrecs;
        rosie_vec_init(&mrecs, rosie_meeting_record_free);
        if (la->db_ready) rosie_meeting_db_list(&la->db, &mrecs);
        if (mrecs.len == 0u && mvdir) rosie_meeting_vault_list(mvdir, &mrecs);
        if (newly_imported > 0u && la->db_ready) {
            RosieAuthzCtx mauthz;
            rpc_make_owner_authz(la, &mauthz);
            if (!mauthz.incognito) {
                size_t ex_lim = mrecs.len < 8u ? mrecs.len : 8u;
                for (size_t i = 0u; i < ex_lim; i++) {
                    const RosieMeetingRecord *mr = (const RosieMeetingRecord *)mrecs.items[i];
                    if (mr && mr->id) {
                        (void)rosie_kg_extract_from_meeting(&la->db, &mauthz, mr, NULL, NULL, NULL);
                    }
                }
            }
        }
        size_t lim = mrecs.len < 40u ? mrecs.len : 40u;
        for (size_t i = 0u; i < lim; i++) {
            const RosieMeetingRecord *r = (const RosieMeetingRecord *)mrecs.items[i];
            if (!r || !r->id) continue;
            RosieMeetingTask tbuf[32];
            size_t tcnt = rosie_meeting_parse_actions(r, tbuf, 32u);
            size_t open_cnt = 0u;
            for (size_t k = 0u; k < tcnt; k++) if (!tbuf[k].done) open_cnt++;
            if (i > 0u) rosie_str_append_char(&sb, ',');
            rosie_str_append_char(&sb, '{');
            bool mf = true;
            rpc_json_kv_str(&sb, &mf, "id", r->id);
            rpc_json_kv_str(&sb, &mf, "title", r->title ? r->title : r->id);
            rpc_json_kv_int(&sb, &mf, "createdTs", (long long)r->created_ts);
            rpc_json_kv_int(&sb, &mf, "durationMs", (long long)r->duration_ms);
            rpc_json_kv_str(&sb, &mf, "template", r->template_name ? r->template_name : "general");
            rpc_json_kv_int(&sb, &mf, "segments", (long long)r->segments.len);
            rpc_json_kv_int(&sb, &mf, "notes", (long long)r->notes.len);
            rpc_json_kv_int(&sb, &mf, "bookmarks", (long long)r->bookmarks.len);
            rpc_json_kv_int(&sb, &mf, "openTasks", (long long)open_cnt);
            rpc_json_kv_int(&sb, &mf, "totalTasks", (long long)tcnt);
            char sprev[180] = "";
            if (r->summary_md && r->summary_md[0]) {
                rosie_strlcpy(sprev, r->summary_md, sizeof(sprev));
                for (char *p = sprev; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
            }
            rpc_json_kv_str(&sb, &mf, "summaryPreview", sprev);
            rosie_str_append_char(&sb, '}');
        }
        rosie_vec_clear(&mrecs);
    }
    rosie_str_append_char(&sb, ']');

    rosie_str_append(&sb, ",\"meetingTasks\":[");
    if (la->db_ready || mvdir) {
        RosieMeetingTask all_tasks[48];
        size_t nt = la->db_ready
                  ? rosie_meeting_db_collect_tasks(&la->db, true, NULL, all_tasks, 48u)
                  : rosie_meeting_collect_tasks(mvdir, true, NULL, all_tasks, 48u);
        for (size_t i = 0u; i < nt; i++) {
            if (i > 0u) rosie_str_append_char(&sb, ',');
            rosie_str_append_char(&sb, '{');
            bool kf = true;
            rpc_json_kv_str(&sb, &kf, "meetingId", all_tasks[i].meeting_id);
            rpc_json_kv_str(&sb, &kf, "meetingTitle", all_tasks[i].meeting_title);
            rpc_json_kv_int(&sb, &kf, "actionIdx", (long long)all_tasks[i].action_idx);
            rpc_json_kv_str(&sb, &kf, "owner", all_tasks[i].owner);
            rpc_json_kv_str(&sb, &kf, "text", all_tasks[i].text);
            rpc_json_kv_bool(&sb, &kf, "done", all_tasks[i].done);
            rosie_str_append_char(&sb, '}');
        }
    }
    rosie_str_append_char(&sb, ']');
    free(mvdir);

    /* Unified SQLite Health Stats & Authorized Personal Memories */
    if (la->db_ready) {
        char dbs_json[512] = "{}";
        (void)rosie_db_format_stats_json(&la->db, dbs_json, sizeof(dbs_json));
        rosie_str_append(&sb, ",\"dbStats\":");
        rosie_str_append(&sb, dbs_json);

        char *mem_json = (char *)calloc(1u, 8192u);
        if (mem_json) {
            (void)rosie_memdb_format_facts_json(&la->db, &authz, mem_json, 8192u);
            rosie_str_append(&sb, ",\"memories\":");
            rosie_str_append(&sb, mem_json);
            free(mem_json);
        }
        char *kg_json = (char *)calloc(1u, 8192u);
        if (kg_json) {
            (void)rosie_memdb_format_kg_json(&la->db, &authz, kg_json, 8192u);
            rosie_str_append(&sb, ",\"kgEdges\":");
            rosie_str_append(&sb, kg_json);
            free(kg_json);
        }
        char *ep_json = (char *)calloc(1u, 4096u);
        if (ep_json) {
            (void)rosie_memdb_format_episodes_json(&la->db, &authz, ep_json, 4096u);
            rosie_str_append(&sb, ",\"episodes\":");
            rosie_str_append(&sb, ep_json);
            free(ep_json);
        }
    }

    rosie_str_append_char(&sb, '}');
    rosie_strlcpy(out, sb.data ? sb.data : "{}", out_cap);
    rosie_str_clear(&sb);
}

bool rosie_linux_agent_companion_rpc(RosieLinuxAgent *la,
                                     const char      *query,
                                     char            *out,
                                     size_t           out_cap) {
    if (!la || !out || out_cap < 4u) return false;
    out[0] = '\0';
    const char *q = query ? query : "";
    while (*q == ' ' || *q == '\t') q++;

    if (strcmp(q, "@sync:all") == 0) {
        rpc_build_sync_json(la, out, out_cap);
        return true;
    }

    if (strncmp(q, "@op:", 4u) == 0) {
        char parts[8][256];
        memset(parts, 0, sizeof(parts));
        size_t np = rpc_split_pipes(q + 4, parts, 8u);
        const char *op = parts[0];

        if (strcmp(op, "iot_toggle") == 0 && np >= 2u && parts[1][0]) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            RosieIotResult ires;
            memset(&ires, 0, sizeof(ires));
            bool dispatched = false;
            bool toggled = false;
            pthread_mutex_lock(&la->iot_mu);
            (void)agent_iot_reload_if_changed(&la->iot_hub, &la->iot_rt);
            if (la->iot_hub.enabled) {
                dispatched = rosie_iot_execute(&la->iot_hub, &authz, parts[1], NULL, "toggle", NULL, &ires);
            }
            if (dispatched) {
                toggled = true;
            } else {
                for (size_t i = 0u; i < la->iot_hub.count; i++) {
                    if (rosie_str_ieq(la->iot_hub.devices[i].id, parts[1]) ||
                        rosie_str_ieq(la->iot_hub.devices[i].name, parts[1])) {
                        la->iot_hub.devices[i].state_on = !la->iot_hub.devices[i].state_on;
                        rosie_strlcpy(la->iot_hub.devices[i].state_str,
                                      la->iot_hub.devices[i].state_on ? "on" : "off",
                                      sizeof(la->iot_hub.devices[i].state_str));
                        toggled = true;
                        break;
                    }
                }
            }
            pthread_mutex_unlock(&la->iot_mu);
            rpc_build_sync_json(la, out, out_cap);
            return toggled;
        }

        if (strcmp(op, "iot_add") == 0 && np >= 4u && parts[1][0]) {
            RosieIotConfig icfg;
            rosie_iot_config_init(&icfg);
            (void)rosie_iot_config_load(NULL, &icfg);
            RosieIotDevice dev;
            memset(&dev, 0, sizeof(dev));
            rosie_workflow_slugify(parts[1], dev.id, sizeof(dev.id));
            if (!dev.id[0]) rosie_strlcpy(dev.id, "device", sizeof(dev.id));
            rosie_strlcpy(dev.name, parts[1], sizeof(dev.name));
            rosie_strlcpy(dev.room, parts[2][0] ? parts[2] : "Office", sizeof(dev.room));
            dev.kind = rosie_iot_dev_kind_parse(parts[3]);
            if (np >= 5u && parts[4][0]) {
                if (strchr(parts[4], '/')) {
                    rosie_strlcpy(dev.mqtt_cmd_topic, parts[4], sizeof(dev.mqtt_cmd_topic));
                } else {
                    rosie_strlcpy(dev.ha_entity_id, parts[4], sizeof(dev.ha_entity_id));
                }
            }
            rosie_strlcpy(dev.state_str, "off", sizeof(dev.state_str));
            bool ok = rosie_iot_config_upsert_device(&icfg, &dev) &&
                      rosie_iot_config_save(NULL, &icfg);
            pthread_mutex_lock(&la->iot_mu);
            (void)agent_iot_reload_if_changed(&la->iot_hub, &la->iot_rt);
            (void)rosie_iot_hub_apply_config(&la->iot_hub, &icfg);
            pthread_mutex_unlock(&la->iot_mu);
            rosie_iot_config_clear(&icfg);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }

        if (strcmp(op, "iot_remove") == 0 && np >= 2u && parts[1][0]) {
            RosieIotConfig icfg;
            rosie_iot_config_init(&icfg);
            bool ok = false;
            if (rosie_iot_config_load(NULL, &icfg)) {
                size_t w = 0u;
                for (size_t i = 0u; i < icfg.device_count; i++) {
                    if (rosie_str_ieq(icfg.devices[i].id, parts[1]) ||
                        rosie_str_ieq(icfg.devices[i].name, parts[1])) {
                        ok = true;
                        continue;
                    }
                    if (w != i) icfg.devices[w] = icfg.devices[i];
                    w++;
                }
                icfg.device_count = w;
                if (ok) ok = rosie_iot_config_save(NULL, &icfg);
                pthread_mutex_lock(&la->iot_mu);
                (void)agent_iot_reload_if_changed(&la->iot_hub, &la->iot_rt);
                (void)rosie_iot_hub_apply_config(&la->iot_hub, &icfg);
                pthread_mutex_unlock(&la->iot_mu);
            }
            rosie_iot_config_clear(&icfg);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }

        if (strcmp(op, "iot_config") == 0 && np >= 6u) {
            RosieIotConfig icfg;
            rosie_iot_config_init(&icfg);
            (void)rosie_iot_config_load(NULL, &icfg);
            icfg.mqtt_enabled = (parts[1][0] == '1' || rosie_str_ieq(parts[1], "true"));
            rosie_strlcpy(icfg.mqtt_host, parts[2], sizeof(icfg.mqtt_host));
            int pnum = atoi(parts[3]);
            icfg.mqtt_port = (pnum >= 1 && pnum <= 65535) ? pnum : 1883;
            icfg.ha_enabled = (parts[4][0] == '1' || rosie_str_ieq(parts[4], "true"));
            rosie_strlcpy(icfg.ha_url, parts[5], sizeof(icfg.ha_url));
            if (np >= 7u && parts[6][0] && strcmp(parts[6], "__KEEP__") != 0) {
                rosie_strlcpy(icfg.ha_token, parts[6], sizeof(icfg.ha_token));
            }
            rosie_iot_config_sync_flags(&icfg);
            bool ok = rosie_iot_config_save(NULL, &icfg);
            pthread_mutex_lock(&la->iot_mu);
            (void)agent_iot_reload_if_changed(&la->iot_hub, &la->iot_rt);
            (void)rosie_iot_hub_apply_config(&la->iot_hub, &icfg);
            pthread_mutex_unlock(&la->iot_mu);
            rosie_iot_config_clear(&icfg);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }

        if (strcmp(op, "iot_discover") == 0) {
            RosieIotConfig icfg;
            rosie_iot_config_init(&icfg);
            (void)rosie_iot_config_load(NULL, &icfg);
            char sum[256] = "";
            int n = rosie_iot_discover_live(&icfg, sum, sizeof(sum));
            if (n > 0) {
                (void)rosie_iot_config_save(NULL, &icfg);
                pthread_mutex_lock(&la->iot_mu);
                (void)rosie_iot_hub_apply_config(&la->iot_hub, &icfg);
                pthread_mutex_unlock(&la->iot_mu);
            }
            rosie_iot_config_clear(&icfg);
            rpc_build_sync_json(la, out, out_cap);
            return n >= 0;
        }

        if (strcmp(op, "wf_run") == 0 && np >= 2u && parts[1][0]) {
            bool ok = rosie_linux_agent_run_workflow(la, parts[1], false, false);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "wf_dry") == 0 && np >= 2u && parts[1][0]) {
            bool ok = rosie_linux_agent_run_workflow(la, parts[1], true, false);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "wf_stop") == 0) {
            (void)rosie_linux_agent_stop_workflow(la, (np >= 2u && parts[1][0]) ? parts[1] : NULL);
            rpc_build_sync_json(la, out, out_cap);
            return true;
        }
        if (strcmp(op, "wf_delete") == 0 && np >= 2u && parts[1][0]) {
            bool ok = false;
            RosieWorkflowStore *wstore = (RosieWorkflowStore *)calloc(1u, sizeof(RosieWorkflowStore));
            char *wdir = rosie_workflow_default_dir();
            if (wstore && wdir) {
                (void)rosie_workflow_load_dir(wstore, wdir);
                const RosieWorkflow *wf = rosie_workflow_find(wstore, parts[1]);
                if (wf && wf->path[0]) ok = rosie_workflow_delete(wf->path);
            }
            free(wdir);
            free(wstore);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "wf_save") == 0 && np >= 2u && parts[1][0]) {
            RosieWorkflow *wf = (RosieWorkflow *)calloc(1u, sizeof(RosieWorkflow));
            char *wdir = rosie_workflow_default_dir();
            bool ok = false;
            if (wf && wdir) {
                (void)rosie_fs_mkdir_p(wdir);
                rosie_workflow_slugify(parts[1], wf->slug, sizeof(wf->slug));
                if (!wf->slug[0]) rosie_strlcpy(wf->slug, "workflow", sizeof(wf->slug));
                snprintf(wf->path, sizeof(wf->path), "%s/%s.yaml", wdir, wf->slug);
                rosie_strlcpy(wf->name, parts[1], sizeof(wf->name));
                if (np >= 3u) rosie_strlcpy(wf->description, parts[2], sizeof(wf->description));
                if (np >= 4u) rosie_strlcpy(wf->schedule, parts[3], sizeof(wf->schedule));
                wf->enabled = true;
                wf->lane = (np >= 5u && rosie_str_ieq(parts[4], "native_fg"))
                    ? ROSIE_WF_LANE_NATIVE_FG : ROSIE_WF_LANE_BROWSER_BG;
                wf->n_steps = 1u;
                rosie_strlcpy(wf->steps[0].id, "step_1", sizeof(wf->steps[0].id));
                wf->steps[0].kind = ROSIE_WF_STEP_THINK;
                rosie_strlcpy(wf->steps[0].prompt,
                              wf->description[0] ? wf->description : wf->name,
                              sizeof(wf->steps[0].prompt));
                rosie_strlcpy(wf->steps[0].into_var, "result", sizeof(wf->steps[0].into_var));
                ok = rosie_workflow_save_file(wf);
            }
            free(wdir);
            free(wf);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }

        if (strcmp(op, "profile_rename") == 0 && np >= 3u && parts[1][0] && parts[2][0]) {
            pthread_mutex_lock(&la->identity_mu);
            agent_reload_spk_vault_locked(la);
            bool ok = rosie_spk_vault_rename(&la->spk_vault, parts[1], parts[2]) &&
                      la->spk_vault_path[0] &&
                      rosie_spk_vault_save(&la->spk_vault, la->spk_vault_path);
            if (ok) {
                la->spk_vault_mtime_us = rosie_fs_mtime_us(la->spk_vault_path);
                if (rosie_str_ieq(la->identity.session_owner, parts[1])) {
                    rosie_strlcpy(la->identity.session_owner, parts[2], sizeof(la->identity.session_owner));
                }
                if (rosie_str_ieq(la->identity.last_turn_speaker, parts[1])) {
                    rosie_strlcpy(la->identity.last_turn_speaker, parts[2], sizeof(la->identity.last_turn_speaker));
                }
            }
            pthread_mutex_unlock(&la->identity_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "profile_role") == 0 && np >= 3u && parts[1][0] && parts[2][0]) {
            RosieRole role = rosie_role_parse(parts[2]);
            pthread_mutex_lock(&la->identity_mu);
            agent_reload_spk_vault_locked(la);
            bool ok = rosie_spk_vault_set_role(&la->spk_vault, parts[1], role) &&
                      la->spk_vault_path[0] &&
                      rosie_spk_vault_save(&la->spk_vault, la->spk_vault_path);
            if (ok) la->spk_vault_mtime_us = rosie_fs_mtime_us(la->spk_vault_path);
            pthread_mutex_unlock(&la->identity_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "profile_prefs") == 0 && np >= 4u && parts[1][0]) {
            pthread_mutex_lock(&la->identity_mu);
            agent_reload_spk_vault_locked(la);
            bool ok = rosie_spk_vault_set_prefs(&la->spk_vault, parts[1],
                                                parts[2][0] ? parts[2] : NULL,
                                                parts[3][0] ? parts[3] : NULL) &&
                      la->spk_vault_path[0] &&
                      rosie_spk_vault_save(&la->spk_vault, la->spk_vault_path);
            if (ok) la->spk_vault_mtime_us = rosie_fs_mtime_us(la->spk_vault_path);
            pthread_mutex_unlock(&la->identity_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "profile_prompt") == 0 && np >= 2u && parts[1][0]) {
            /* Extract raw prompt after second '|' so prompt can contain punctuation cleanly. */
            const char *p1 = strchr(q + 4, '|');
            const char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
            const char *prompt_txt = p2 ? (p2 + 1) : "";
            pthread_mutex_lock(&la->identity_mu);
            agent_reload_spk_vault_locked(la);
            bool ok = rosie_spk_vault_set_agent_prompt(&la->spk_vault, parts[1], prompt_txt) &&
                      la->spk_vault_path[0] &&
                      rosie_spk_vault_save(&la->spk_vault, la->spk_vault_path);
            if (ok) la->spk_vault_mtime_us = rosie_fs_mtime_us(la->spk_vault_path);
            pthread_mutex_unlock(&la->identity_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "vault_encrypt_default") == 0 && np >= 2u) {
            bool en = (strcmp(parts[1], "1") == 0 || rosie_str_ieq(parts[1], "true"));
            pthread_mutex_lock(&la->cfg_mu);
            la->cfg.vault_encrypt_default = en;
            VoxConfig ccopy;
            memset(&ccopy, 0, sizeof(ccopy));
            vox_config_clone(&ccopy, &la->cfg);
            pthread_mutex_unlock(&la->cfg_mu);
            if (la->vault_store_ready) rosie_vault_store_set_encrypt_default(&la->vault_store, en);
            char *cpath = rosie_config_default_path();
            if (cpath) {
                (void)rosie_config_save_privacy(cpath, &ccopy);
                free(cpath);
            }
            vox_config_clear(&ccopy);
            rpc_build_sync_json(la, out, out_cap);
            return true;
        }
        if (strcmp(op, "vault_read") == 0 && np >= 2u && parts[1][0] && la->vault_store_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            return rosie_vault_format_reader_json(&la->vault_store, &authz, parts[1], out, out_cap);
        }
        if (strcmp(op, "vault_section") == 0 && np >= 3u && parts[1][0] && la->vault_store_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            int64_t sid = strtoll(parts[2], NULL, 10);
            char *body = NULL;
            bool ok = rosie_vault_read_section(&la->vault_store, &authz, parts[1], sid, &body);
            RosieStr js;
            rosie_str_init(&js, 512u);
            rosie_str_append_fmt(&js, "{\"ok\":%s,\"body\":\"", ok ? "true" : "false");
            rosie_json_append_escaped(&js, body ? body : "");
            rosie_str_append(&js, "\"}");
            rosie_strlcpy(out, js.data ? js.data : "{}", out_cap);
            rosie_str_clear(&js);
            free(body);
            return ok;
        }
        if (strcmp(op, "vault_link") == 0 && np >= 3u && parts[1][0] && parts[2][0] && la->vault_store_ready) {
            bool ok = rosie_vault_link(&la->vault_store, "meeting", parts[1], "file", parts[2], "references");
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "vault_unlink") == 0 && np >= 3u && parts[1][0] && parts[2][0] && la->vault_store_ready) {
            bool ok = rosie_vault_unlink(&la->vault_store, "meeting", parts[1], "file", parts[2]);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "vault_trash") == 0 && np >= 2u && parts[1][0] && la->vault_store_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            bool ok = rosie_vault_trash_file(&la->vault_store, &authz, parts[1]);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "vault_restore") == 0 && np >= 2u && parts[1][0] && la->vault_store_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            bool ok = rosie_vault_restore_file(&la->vault_store, &authz, parts[1]);
            if (ok) (void)rosie_vault_drain_jobs(&la->vault_store, &authz, 4u);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "vault_purge") == 0 && np >= 2u && parts[1][0] && la->vault_store_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            uint32_t n = rosie_vault_purge_trashed(&la->vault_store, &authz, parts[1], 0);
            rpc_build_sync_json(la, out, out_cap);
            return n > 0u;
        }
        if (strcmp(op, "vault_retry") == 0 && np >= 2u && parts[1][0] && la->vault_store_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            bool ok = rosie_vault_retry_index(&la->vault_store, parts[1]);
            if (ok) (void)rosie_vault_drain_jobs(&la->vault_store, &authz, 4u);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "vault_reconcile") == 0 && la->vault_store_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            bool ok = rosie_vault_reconcile(&la->vault_store, &authz, NULL);
            if (ok) (void)rosie_vault_drain_jobs(&la->vault_store, &authz, 32u);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        /* Unified Cross-Everything Hybrid (FTS5 + Semantic RRF) Search + Memory/KG CRUD + DB Stats */
        if (strcmp(op, "unified_search") == 0 && np >= 2u && parts[1][0] && la->db_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            const RosieEmbedder *emb = la->vault_store_ready ? &la->embedder : NULL;
            return rosie_unified_search_hybrid_json(&la->db, &authz, emb, parts[1], out, out_cap) > 0u;
        }
        if (strcmp(op, "kg_forget") == 0 && np >= 2u && parts[1][0] && la->db_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            int64_t eid = (int64_t)strtoll(parts[1], NULL, 10);
            bool ok = rosie_memdb_kg_forget_edge(&la->db, &authz, eid);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "db_stats") == 0 && la->db_ready) {
            return rosie_db_format_stats_json(&la->db, out, out_cap) > 0u;
        }
        if (strcmp(op, "memory_add") == 0 && np >= 4u && parts[2][0] && parts[3][0] && la->db_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            RosieScope sc = rosie_str_ieq(parts[1], "shared") ? ROSIE_SCOPE_EVERYONE : ROSIE_SCOPE_PRIVATE;
            const char *cat = (np >= 5u && parts[4][0]) ? parts[4] : "fact";
            bool ok = rosie_memdb_upsert_fact(&la->db, &authz, sc, cat, parts[2], parts[3],
                                              "companion", "manual", true);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "memory_forget") == 0 && np >= 2u && parts[1][0] && la->db_ready) {
            RosieAuthzCtx authz;
            rpc_make_owner_authz(la, &authz);
            char *endp = NULL;
            long long fid = strtoll(parts[1], &endp, 10);
            size_t n = (endp && *endp == '\0' && fid > 0)
                     ? rosie_memdb_forget_fact(&la->db, &authz, (int64_t)fid, NULL)
                     : rosie_memdb_forget_fact(&la->db, &authz, 0, parts[1]);
            rpc_build_sync_json(la, out, out_cap);
            return n > 0u;
        }
        if (strcmp(op, "profile_delete") == 0 && np >= 2u && parts[1][0]) {
            pthread_mutex_lock(&la->identity_mu);
            agent_reload_spk_vault_locked(la);
            bool ok = rosie_spk_vault_delete(&la->spk_vault, parts[1]) &&
                      la->spk_vault_path[0] &&
                      rosie_spk_vault_save(&la->spk_vault, la->spk_vault_path);
            if (ok) la->spk_vault_mtime_us = rosie_fs_mtime_us(la->spk_vault_path);
            pthread_mutex_unlock(&la->identity_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }

        /* Milestone 84: Pluggable Provider, Model & Role-Binding Companion CRUD */
        if (strcmp(op, "provider_template") == 0 && np >= 2u && parts[1][0]) {
            RosieProvider pr;
            bool ok = rosie_provider_template_apply(&pr, parts[1]);
            if (ok) {
                if (np >= 3u && parts[2][0]) rosie_strlcpy(pr.name, parts[2], sizeof(pr.name));
                if (np >= 4u && parts[3][0]) rosie_strlcpy(pr.api_key, parts[3], sizeof(pr.api_key));
                pthread_mutex_lock(&la->infer_mu);
                (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
                ok = rosie_model_registry_upsert_provider(&la->infer.reg, &pr) &&
                     rosie_model_registry_save(&la->infer.reg, NULL);
                pthread_mutex_unlock(&la->infer_mu);
            }
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "provider_save") == 0 && np >= 5u && parts[2][0]) {
            RosieProvider pr;
            rosie_provider_init_defaults(&pr);
            rosie_strlcpy(pr.id, parts[1], sizeof(pr.id));
            rosie_strlcpy(pr.name, parts[2], sizeof(pr.name));
            pr.driver = rosie_provider_driver_parse(parts[3]);
            rosie_strlcpy(pr.base_url, parts[4], sizeof(pr.base_url));
            if (np >= 6u) rosie_strlcpy(pr.api_key, parts[5], sizeof(pr.api_key));
            if (np >= 7u && parts[6][0]) pr.privacy_zone = rosie_privacy_zone_parse(parts[6]);
            if (np >= 8u && parts[7][0]) pr.allow_vault_to_cloud = (strcmp(parts[7], "1") == 0 || rosie_str_ieq(parts[7], "true"));
            pthread_mutex_lock(&la->infer_mu);
            (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
            bool ok = rosie_model_registry_upsert_provider(&la->infer.reg, &pr) &&
                      rosie_model_registry_save(&la->infer.reg, NULL);
            pthread_mutex_unlock(&la->infer_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "provider_delete") == 0 && np >= 2u && parts[1][0]) {
            pthread_mutex_lock(&la->infer_mu);
            (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
            bool ok = rosie_model_registry_delete_provider(&la->infer.reg, parts[1]) &&
                      rosie_model_registry_save(&la->infer.reg, NULL);
            pthread_mutex_unlock(&la->infer_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "provider_fetch") == 0 && np >= 2u && parts[1][0]) {
            RosieModelSpec discovered[32];
            char err[128] = "";
            pthread_mutex_lock(&la->infer_mu);
            (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
            size_t nd = rosie_infer_list_provider_models(&la->infer, parts[1], discovered, 32u, err, sizeof(err));
            pthread_mutex_unlock(&la->infer_mu);
            RosieStr js;
            rosie_str_init(&js, 1024u);
            rosie_str_append_fmt(&js, "{\"ok\":%s,\"count\":%zu,\"error\":\"", nd > 0u ? "true" : "false", nd);
            rosie_json_append_escaped(&js, err);
            rosie_str_append(&js, "\",\"models\":[");
            for (size_t i = 0u; i < nd; i++) {
                if (i > 0u) rosie_str_append_char(&js, ',');
                rosie_str_append(&js, "{\"id\":\"");
                rosie_json_append_escaped(&js, discovered[i].model_id);
                rosie_str_append(&js, "\",\"name\":\"");
                rosie_json_append_escaped(&js, discovered[i].display_name);
                rosie_str_append_fmt(&js, "\",\"caps\":%u,\"ctx\":%d}",
                                     (unsigned)rosie_model_effective_caps(&discovered[i]),
                                     discovered[i].context_window);
            }
            rosie_str_append(&js, "]}");
            rosie_strlcpy(out, js.data ? js.data : "{}", out_cap);
            rosie_str_clear(&js);
            return nd > 0u;
        }
        if (strcmp(op, "model_save") == 0 && np >= 5u && parts[3][0] && parts[4][0]) {
            RosieModelSpec m;
            rosie_model_spec_init_defaults(&m);
            rosie_strlcpy(m.id, parts[1], sizeof(m.id));
            rosie_strlcpy(m.display_name, parts[2][0] ? parts[2] : parts[4], sizeof(m.display_name));
            rosie_strlcpy(m.provider_id, parts[3], sizeof(m.provider_id));
            rosie_strlcpy(m.model_id, parts[4], sizeof(m.model_id));
            if (np >= 6u && parts[5][0]) (void)rosie_model_apply_control(&m, "cap_vision", parts[5]);
            if (np >= 7u && parts[6][0]) (void)rosie_model_apply_control(&m, "thinking_mode", parts[6]);
            pthread_mutex_lock(&la->infer_mu);
            (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
            bool ok = rosie_model_registry_upsert_model(&la->infer.reg, &m) &&
                      rosie_model_registry_save(&la->infer.reg, NULL);
            pthread_mutex_unlock(&la->infer_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "model_rebind") == 0 && np >= 3u && parts[1][0] && parts[2][0]) {
            pthread_mutex_lock(&la->infer_mu);
            (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
            bool ok = rosie_model_registry_rebind_model_provider(&la->infer.reg, parts[1], parts[2]) &&
                      rosie_model_registry_save(&la->infer.reg, NULL);
            pthread_mutex_unlock(&la->infer_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "model_ctrl") == 0 && np >= 4u && parts[1][0] && parts[2][0]) {
            pthread_mutex_lock(&la->infer_mu);
            (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
            RosieModelSpec *m = rosie_model_registry_find_model(&la->infer.reg, parts[1]);
            bool ok = m && rosie_model_apply_control(m, parts[2], parts[3]) &&
                      rosie_model_registry_save(&la->infer.reg, NULL);
            pthread_mutex_unlock(&la->infer_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "model_delete") == 0 && np >= 2u && parts[1][0]) {
            pthread_mutex_lock(&la->infer_mu);
            (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
            bool ok = rosie_model_registry_delete_model(&la->infer.reg, parts[1]) &&
                      rosie_model_registry_save(&la->infer.reg, NULL);
            pthread_mutex_unlock(&la->infer_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "model_probe") == 0 && np >= 2u && parts[1][0]) {
            bool test_v = (np >= 3u && (strcmp(parts[2], "1") == 0 || rosie_str_ieq(parts[2], "true")));
            RosieProbeResult pr;
            pthread_mutex_lock(&la->infer_mu);
            (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
            bool ok = rosie_infer_probe_model(&la->infer, parts[1], test_v, &pr);
            (void)rosie_model_registry_save(&la->infer.reg, NULL);
            pthread_mutex_unlock(&la->infer_mu);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "bind_set") == 0 && np >= 3u && parts[1][0]) {
            RosieModelRole role = ROSIE_MROLE_CHAT;
            bool ok = rosie_model_role_parse(parts[1], &role);
            char err[128] = "";
            if (ok) {
                RosieRoleBinding rb;
                memset(&rb, 0, sizeof(rb));
                rb.override_thinking = -1;
                rb.override_temp     = -1.0f;
                rosie_strlcpy(rb.primary_model_id, parts[2], sizeof(rb.primary_model_id));
                if (np >= 4u && parts[3][0]) {
                    const char *fp = parts[3];
                    while (*fp && rb.fallback_count < ROSIE_MAX_FALLBACKS) {
                        const char *cm = strchr(fp, ',');
                        size_t fl = cm ? (size_t)(cm - fp) : strlen(fp);
                        if (fl > 0u) {
                            if (fl >= 64u) fl = 63u;
                            memcpy(rb.fallback_ids[rb.fallback_count], fp, fl);
                            rb.fallback_ids[rb.fallback_count][fl] = '\0';
                            rb.fallback_count++;
                        }
                        if (!cm) break;
                        fp = cm + 1;
                    }
                }
                if (np >= 5u && parts[4][0] && !rosie_str_ieq(parts[4], "inherit")) {
                    rb.override_thinking = (int)rosie_thinking_mode_parse(parts[4]);
                }
                pthread_mutex_lock(&la->infer_mu);
                (void)rosie_model_registry_reload_if_changed(&la->infer.reg);
                ok = rosie_model_registry_set_binding(&la->infer.reg, role, &rb, err, sizeof(err)) &&
                     rosie_model_registry_save(&la->infer.reg, NULL);
                pthread_mutex_unlock(&la->infer_mu);
            }
            if (!ok && err[0]) {
                snprintf(out, out_cap, "{\"ok\":false,\"error\":\"%.120s\"}", err);
                return false;
            }
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }

        /* Full Meeting Assistant & Vault Companion RPCs */
        if (strcmp(op, "mtg_get") == 0 && np >= 2u && parts[1][0]) {
            VoxConfig mcfg;
            agent_clone_config(la, &mcfg);
            char *mvdir = rosie_meeting_vault_dir(&mcfg);
            vox_config_clear(&mcfg);
            RosieMeetingRecord rec;
            rosie_meeting_record_init(&rec);
            bool ok = mvdir && rosie_meeting_load(mvdir, parts[1], &rec);
            free(mvdir);
            if (!ok) {
                rosie_meeting_record_clear(&rec);
                snprintf(out, out_cap, "{\"ok\":false,\"error\":\"meeting not found\"}");
                return false;
            }
            RosieStr js;
            rosie_str_init(&js, 4096u);
            rosie_str_append(&js, "{\"ok\":true,\"id\":\"");
            rosie_json_append_escaped(&js, rec.id ? rec.id : parts[1]);
            rosie_str_append(&js, "\",\"title\":\"");
            rosie_json_append_escaped(&js, rec.title ? rec.title : parts[1]);
            rosie_str_append_fmt(&js, "\",\"createdTs\":%lld,\"durationMs\":%lld,\"template\":\"",
                                 (long long)rec.created_ts, (long long)rec.duration_ms);
            rosie_json_append_escaped(&js, rec.template_name ? rec.template_name : "general");
            rosie_str_append(&js, "\",\"summaryMd\":\"");
            rosie_json_append_escaped(&js, rec.summary_md ? rec.summary_md : "");
            rosie_str_append(&js, "\",\"tasks\":[");
            RosieMeetingTask tbuf[48];
            size_t tcnt = rosie_meeting_parse_actions(&rec, tbuf, 48u);
            for (size_t i = 0u; i < tcnt; i++) {
                if (i > 0u) rosie_str_append_char(&js, ',');
                rosie_str_append_char(&js, '{');
                bool kf = true;
                rpc_json_kv_int(&js, &kf, "actionIdx", (long long)tbuf[i].action_idx);
                rpc_json_kv_str(&js, &kf, "owner", tbuf[i].owner);
                rpc_json_kv_str(&js, &kf, "text", tbuf[i].text);
                rpc_json_kv_bool(&js, &kf, "done", tbuf[i].done);
                rosie_str_append_char(&js, '}');
            }
            rosie_str_append(&js, "],\"notes\":[");
            for (size_t i = 0u; i < rec.notes.len; i++) {
                const RosieMeetingNote *n = (const RosieMeetingNote *)rec.notes.items[i];
                if (!n) continue;
                if (i > 0u) rosie_str_append_char(&js, ',');
                rosie_str_append_char(&js, '{');
                bool nf = true;
                rpc_json_kv_int(&js, &nf, "offsetMs", (long long)n->offset_ms);
                rpc_json_kv_str(&js, &nf, "text", n->text ? n->text : "");
                rosie_str_append_char(&js, '}');
            }
            rosie_str_append(&js, "],\"bookmarks\":[");
            for (size_t i = 0u; i < rec.bookmarks.len; i++) {
                const RosieMeetingBookmark *b = (const RosieMeetingBookmark *)rec.bookmarks.items[i];
                if (!b) continue;
                if (i > 0u) rosie_str_append_char(&js, ',');
                rosie_str_append_char(&js, '{');
                bool bf = true;
                rpc_json_kv_int(&js, &bf, "offsetMs", (long long)b->offset_ms);
                rpc_json_kv_str(&js, &bf, "caption", b->caption ? b->caption : "");
                rosie_str_append_char(&js, '}');
            }
            rosie_str_append(&js, "],\"qas\":[");
            for (size_t i = 0u; i < rec.qas.len; i++) {
                const RosieMeetingQa *qa = (const RosieMeetingQa *)rec.qas.items[i];
                if (!qa) continue;
                if (i > 0u) rosie_str_append_char(&js, ',');
                rosie_str_append_char(&js, '{');
                bool qf = true;
                rpc_json_kv_int(&js, &qf, "offsetMs", (long long)qa->offset_ms);
                rpc_json_kv_str(&js, &qf, "question", qa->question ? qa->question : "");
                rpc_json_kv_str(&js, &qf, "answer", qa->answer ? qa->answer : "");
                rosie_str_append_char(&js, '}');
            }
            rosie_str_append(&js, "],\"segments\":[");
            size_t seg_lim = rec.segments.len < 200u ? rec.segments.len : 200u;
            for (size_t i = 0u; i < seg_lim; i++) {
                const RosieMeetingSegment *sg = (const RosieMeetingSegment *)rec.segments.items[i];
                if (!sg) continue;
                if (i > 0u) rosie_str_append_char(&js, ',');
                rosie_str_append_char(&js, '{');
                bool sf2 = true;
                rpc_json_kv_int(&js, &sf2, "offsetMs", (long long)sg->offset_ms);
                rpc_json_kv_str(&js, &sf2, "speaker", sg->speaker ? sg->speaker : "Speaker");
                rpc_json_kv_str(&js, &sf2, "text", sg->text ? sg->text : "");
                rosie_str_append_char(&js, '}');
            }
            rosie_str_append(&js, "],\"linkedFiles\":[");
            if (la->vault_store_ready) {
                RosieAuthzCtx lf_az;
                rpc_make_owner_authz(la, &lf_az);
                RosieVaultFileRecord lfs[16];
                size_t nlf = rosie_vault_list_linked_files(&la->vault_store, &lf_az, "meeting", parts[1], lfs, 16u);
                for (size_t i = 0u; i < nlf; i++) {
                    if (i > 0u) rosie_str_append_char(&js, ',');
                    rosie_str_append(&js, "{\"file_id\":\"");
                    rosie_json_append_escaped(&js, lfs[i].file_id);
                    rosie_str_append(&js, "\",\"title\":\"");
                    rosie_json_append_escaped(&js, lfs[i].title);
                    rosie_str_append(&js, "\",\"rel_path\":\"");
                    rosie_json_append_escaped(&js, lfs[i].rel_path);
                    rosie_str_append(&js, "\",\"scope\":\"");
                    rosie_json_append_escaped(&js, lfs[i].scope);
                    rosie_str_append_fmt(&js, "\",\"size_bytes\":%llu,\"index_state\":%d}",
                                         (unsigned long long)lfs[i].size_bytes, lfs[i].index_state);
                }
            }
            rosie_str_append(&js, "]}");
            rosie_strlcpy(out, js.data ? js.data : "{}", out_cap);
            rosie_str_clear(&js);
            rosie_meeting_record_clear(&rec);
            return true;
        }
        if (strcmp(op, "mtg_action_toggle") == 0 && np >= 3u && parts[1][0]) {
            VoxConfig mcfg;
            agent_clone_config(la, &mcfg);
            char *mvdir = rosie_meeting_vault_dir(&mcfg);
            vox_config_clear(&mcfg);
            RosieMeetingRecord rec;
            rosie_meeting_record_init(&rec);
            bool ok = false;
            if (mvdir && rosie_meeting_load(mvdir, parts[1], &rec)) {
                size_t idx = (size_t)strtoul(parts[2], NULL, 10);
                bool ndone = false;
                ok = rosie_meeting_toggle_action(mvdir, &rec, idx, &ndone);
                if (ok && la->db_ready) (void)rosie_meeting_db_upsert(&la->db, &rec);
            } else if (la->db_ready) {
                size_t idx = (size_t)strtoul(parts[2], NULL, 10);
                bool ndone = false;
                ok = rosie_meeting_db_toggle_action(&la->db, mvdir, parts[1], idx, &ndone);
            }
            rosie_meeting_record_clear(&rec);
            free(mvdir);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "mtg_vault_rename_speaker") == 0 && np >= 4u && parts[1][0] && parts[2][0] && parts[3][0]) {
            VoxConfig mcfg;
            agent_clone_config(la, &mcfg);
            char *mvdir = rosie_meeting_vault_dir(&mcfg);
            vox_config_clear(&mcfg);
            RosieMeetingRecord rec;
            rosie_meeting_record_init(&rec);
            bool ok = false;
            if (mvdir && rosie_meeting_load(mvdir, parts[1], &rec)) {
                ok = rosie_meeting_rename_speaker(mvdir, &rec, parts[2], parts[3]) > 0u;
                if (ok && la->db_ready) (void)rosie_meeting_db_upsert(&la->db, &rec);
            } else if (la->db_ready) {
                ok = rosie_meeting_db_rename_speaker(&la->db, mvdir, parts[1], parts[2], parts[3]) > 0u;
            }
            rosie_meeting_record_clear(&rec);
            free(mvdir);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strcmp(op, "mtg_export") == 0 && np >= 3u && parts[1][0]) {
            VoxConfig mcfg;
            agent_clone_config(la, &mcfg);
            char *mvdir = rosie_meeting_vault_dir(&mcfg);
            vox_config_clear(&mcfg);
            RosieMeetingRecord rec;
            rosie_meeting_record_init(&rec);
            RosieMeetingExportFmt fmt = ROSIE_EXPORT_MD;
            (void)rosie_meeting_parse_export_fmt(parts[2], &fmt);
            char *exported = NULL;
            if (mvdir && rosie_meeting_load(mvdir, parts[1], &rec)) {
                exported = rosie_meeting_export_format(&rec, fmt);
            }
            rosie_meeting_record_clear(&rec);
            free(mvdir);
            RosieStr js;
            rosie_str_init(&js, 1024u);
            rosie_str_append_fmt(&js, "{\"ok\":%s,\"format\":\"", exported ? "true" : "false");
            rosie_json_append_escaped(&js, parts[2]);
            rosie_str_append(&js, "\",\"content\":\"");
            rosie_json_append_escaped(&js, exported ? exported : "");
            rosie_str_append(&js, "\"}");
            rosie_strlcpy(out, js.data ? js.data : "{}", out_cap);
            rosie_str_clear(&js);
            free(exported);
            return exported != NULL;
        }
        if (strcmp(op, "mtg_delete") == 0 && np >= 2u && parts[1][0]) {
            VoxConfig mcfg;
            agent_clone_config(la, &mcfg);
            char *mvdir = rosie_meeting_vault_dir(&mcfg);
            vox_config_clear(&mcfg);
            bool ok = false;
            if (la->db_ready && rosie_meeting_db_delete(&la->db, parts[1])) ok = true;
            if (mvdir && rosie_meeting_delete(mvdir, parts[1])) ok = true;
            free(mvdir);
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }
        if (strncmp(op, "mtg_", 4u) == 0) {
            pthread_mutex_lock(&la->cfg_mu);
            RosieLinuxMeetingCompOpCb mop_cb = la->meeting_comp_op_cb;
            void *mcomp_ud = la->meeting_comp_ud;
            pthread_mutex_unlock(&la->cfg_mu);
            if (!mop_cb) {
                snprintf(out, out_cap, "{\"ok\":false,\"error\":\"meeting engine inactive\"}");
                return false;
            }
            char mreply[4096] = "";
            bool ok = mop_cb(op, np >= 2u ? parts[1] : "", np >= 3u ? parts[2] : "",
                             mreply, sizeof(mreply), mcomp_ud);
            if (strcmp(op, "mtg_vault_ask") == 0) {
                RosieStr js;
                rosie_str_init(&js, 1024u);
                rosie_str_append_fmt(&js, "{\"ok\":%s,\"answer\":\"", ok ? "true" : "false");
                rosie_json_append_escaped(&js, mreply);
                rosie_str_append(&js, "\"}");
                rosie_strlcpy(out, js.data ? js.data : "{}", out_cap);
                rosie_str_clear(&js);
                return ok;
            }
            rpc_build_sync_json(la, out, out_cap);
            return ok;
        }

        snprintf(out, out_cap, "{\"ok\":false,\"error\":\"unknown op\"}");
        return false;
    }

    /* Standard Drop-Vault search / overview (`""` or `"*"` lists all owner vault docs!) */
    RosieAuthzCtx authz;
    rpc_make_owner_authz(la, &authz);
    const char *eff_q = (strcmp(q, "*") == 0) ? "" : q;
    size_t n = 0u;
    if (la->vault_store_ready && eff_q[0]) {
        n = rosie_vault_format_rag_context(&la->vault_store, &authz, NULL, eff_q, "all", NULL, out, out_cap);
    }
    if (n == 0u) {
        const uint8_t *ek = la->has_enc_key ? la->enc_key : NULL;
        n = rosie_runtime_vault_search_or_overview(&authz, ek, eff_q, out, out_cap);
    }
    if (n == 0u) {
        rosie_strlcpy(out, "No matching documents in your Drop-Vault.", out_cap);
    }
    return true;
}

bool rosie_linux_agent_vault_blob(RosieLinuxAgent          *la,
                                  const VwpVaultBlobReqMsg *req,
                                  VwpVaultBlobRespMsg      *resp_out) {
    if (!la || !la->vault_store_ready || !req || !resp_out) return false;
    RosieAuthzCtx authz;
    rpc_make_owner_authz(la, &authz);
    return rosie_vault_handle_vwp_blob(&la->vault_store, &authz, req, resp_out);
}

/* ---------- Slice 4: Sub-Millisecond Hyprland Cursor Query, Live Stream Capture & Remote Input ---------- */

static bool linux_query_cursor_fast(int32_t *cx_out, int32_t *cy_out) {
    if (!cx_out || !cy_out) return false;
    const char *sig = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    const char *rt  = getenv("XDG_RUNTIME_DIR");
    if (!sig || !*sig || !rt || !*rt) return false;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;

    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    int n = snprintf(sun.sun_path, sizeof(sun.sun_path), "%s/hypr/%s/.socket.sock", rt, sig);
    if (n <= 0 || (size_t)n >= sizeof(sun.sun_path)) {
        close(fd);
        return false;
    }
    struct timeval tv = { .tv_sec = 0, .tv_usec = 25000 };
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    bool ok = false;
    if (connect(fd, (struct sockaddr *)&sun, sizeof(sun)) == 0) {
        const char *cmd = "cursorpos";
        if (write(fd, cmd, 9u) == 9) {
            char buf[64];
            ssize_t r = read(fd, buf, sizeof(buf) - 1u);
            if (r > 0) {
                buf[r] = '\0';
                int x = 0, y = 0;
                if (sscanf(buf, "%d, %d", &x, &y) == 2 || sscanf(buf, "%d,%d", &x, &y) == 2) {
                    *cx_out = x;
                    *cy_out = y;
                    ok = true;
                }
            }
        }
    }
    close(fd);
    return ok;
}

static bool linux_stream_capture_rgba(void     *ctx,
                                      uint64_t  win_id,
                                      uint8_t **rgba_out,
                                      int32_t  *w_out,
                                      int32_t  *h_out,
                                      int32_t  *stride_out,
                                      int32_t  *origin_x_out,
                                      int32_t  *origin_y_out,
                                      bool     *has_cursor_out,
                                      uint16_t *cursor_x_norm_out,
                                      uint16_t *cursor_y_norm_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !rgba_out || !w_out || !h_out || !stride_out) return false;

    pthread_mutex_lock(&la->stream_cap_mu);
    if (!la->universal_cap) la->universal_cap = rosie_linux_capture_create();
    RosieLinuxCapture *ucap = la->universal_cap;
    pthread_mutex_unlock(&la->stream_cap_mu);

    const RosieScreenCaptureBackend *be = rosie_linux_capture_backend(ucap);
    if (!be || !be->capture_rgba) return false;

    bool got = be->capture_rgba(be->ctx, win_id, rgba_out, w_out, h_out, stride_out,
                                origin_x_out, origin_y_out, has_cursor_out,
                                cursor_x_norm_out, cursor_y_norm_out);

    /* Enrich cursor position on Wayland compositors when backend didn't populate it */
    if (got && win_id == 0u && has_cursor_out && !(*has_cursor_out) &&
        cursor_x_norm_out && cursor_y_norm_out && *w_out > 0 && *h_out > 0) {
        int32_t cx = 0, cy = 0;
        if (linux_query_cursor_fast(&cx, &cy)) {
            *has_cursor_out    = true;
            *cursor_x_norm_out = rosie_remote_px_to_norm(cx, 0, *w_out);
            *cursor_y_norm_out = rosie_remote_px_to_norm(cy, 0, *h_out);
        }
    }
    return got;
}

static bool linux_stream_list_windows(void *ctx, VwpScreenWindowsMsg *out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !out) return false;
    pthread_mutex_lock(&la->stream_cap_mu);
    if (!la->universal_cap) la->universal_cap = rosie_linux_capture_create();
    RosieLinuxCapture *ucap = la->universal_cap;
    pthread_mutex_unlock(&la->stream_cap_mu);

    const RosieScreenCaptureBackend *be = rosie_linux_capture_backend(ucap);
    return (be && be->list_windows) ? be->list_windows(be->ctx, out) : false;
}

static bool linux_stream_capture_gpu(void          *ctx,
                                     uint64_t       win_id,
                                     RosieGpuFrame *frame_out,
                                     int32_t       *origin_x_out,
                                     int32_t       *origin_y_out,
                                     bool          *has_cursor_out,
                                     uint16_t      *cursor_x_norm_out,
                                     uint16_t      *cursor_y_norm_out) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la || !frame_out) return false;
    pthread_mutex_lock(&la->stream_cap_mu);
    if (!la->universal_cap) la->universal_cap = rosie_linux_capture_create();
    RosieLinuxCapture *ucap = la->universal_cap;
    pthread_mutex_unlock(&la->stream_cap_mu);

    const RosieScreenCaptureBackend *be = rosie_linux_capture_backend(ucap);
    if (!be || !be->capture_gpu) return false;
    bool got = be->capture_gpu(be->ctx, win_id, frame_out, origin_x_out, origin_y_out,
                               has_cursor_out, cursor_x_norm_out, cursor_y_norm_out);
    if (got && win_id == 0u && has_cursor_out && !(*has_cursor_out) &&
        cursor_x_norm_out && cursor_y_norm_out && frame_out->width > 0 && frame_out->height > 0) {
        int32_t cx = 0, cy = 0;
        int32_t ox = origin_x_out ? *origin_x_out : 0;
        int32_t oy = origin_y_out ? *origin_y_out : 0;
        if (linux_query_cursor_fast(&cx, &cy)) {
            *has_cursor_out    = true;
            *cursor_x_norm_out = rosie_remote_px_to_norm(cx, ox, frame_out->width);
            *cursor_y_norm_out = rosie_remote_px_to_norm(cy, oy, frame_out->height);
        }
    }
    return got;
}

static void linux_stream_set_frame_notify(void *ctx, void (*cb)(void *ud), void *ud) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la) return;
    pthread_mutex_lock(&la->stream_cap_mu);
    if (!la->universal_cap) la->universal_cap = rosie_linux_capture_create();
    RosieLinuxCapture *ucap = la->universal_cap;
    pthread_mutex_unlock(&la->stream_cap_mu);
    const RosieScreenCaptureBackend *be = rosie_linux_capture_backend(ucap);
    if (be && be->set_frame_notify) be->set_frame_notify(be->ctx, cb, ud);
}

static void linux_stream_set_target_output(void *ctx, const char *output_name) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    if (!la) return;
    pthread_mutex_lock(&la->stream_cap_mu);
    if (!la->universal_cap) la->universal_cap = rosie_linux_capture_create();
    RosieLinuxCapture *ucap = la->universal_cap;
    pthread_mutex_unlock(&la->stream_cap_mu);
    const RosieScreenCaptureBackend *be = rosie_linux_capture_backend(ucap);
    if (be && be->set_target_output) be->set_target_output(be->ctx, output_name);
}

const RosieScreenCaptureBackend *rosie_linux_agent_screen_capture_backend(RosieLinuxAgent *la) {
    if (!la) return NULL;
    la->stream_cap_be.name              = "linux-universal-stream";
    la->stream_cap_be.capture_rgba      = linux_stream_capture_rgba;
    la->stream_cap_be.capture_gpu       = linux_stream_capture_gpu;
    la->stream_cap_be.set_frame_notify  = linux_stream_set_frame_notify;
    la->stream_cap_be.set_target_output = linux_stream_set_target_output;
    la->stream_cap_be.list_windows      = linux_stream_list_windows;
    la->stream_cap_be.ctx               = la;
    return &la->stream_cap_be;
}

const RosieVirtualDisplayBackend *rosie_linux_agent_virtual_display_backend(RosieLinuxAgent *la) {
    if (!la) return NULL;
    pthread_mutex_lock(&la->stream_cap_mu);
    if (!la->vdisplay) la->vdisplay = rosie_linux_vdisplay_create();
    RosieLinuxVDisplay *vd = la->vdisplay;
    pthread_mutex_unlock(&la->stream_cap_mu);
    return rosie_linux_vdisplay_backend(vd);
}

const RosieGameInputBackend *rosie_linux_agent_game_input_backend(RosieLinuxAgent *la) {
    if (!la) return NULL;
    pthread_mutex_lock(&la->stream_cap_mu);
    if (!la->game_input) la->game_input = rosie_linux_game_input_new();
    RosieLinuxGameInput *gi = la->game_input;
    pthread_mutex_unlock(&la->stream_cap_mu);
    return rosie_linux_game_input_backend(gi);
}

void rosie_linux_agent_set_target_output(RosieLinuxAgent *la, const char *output_name) {
    (void)la;
    const RosieCuInputBackend *inp = rosie_cu_input_backend();
    if (inp && inp->set_target_output) inp->set_target_output(output_name);
}

bool rosie_linux_agent_remote_input(RosieLinuxAgent         *la,
                                    const VwpRemoteInputMsg *in,
                                    int32_t                  src_x,
                                    int32_t                  src_y,
                                    int32_t                  src_w,
                                    int32_t                  src_h) {
    if (!la || !in) return false;
    const RosieCuInputBackend *inp = rosie_cu_input_backend();
    if (!inp) return false;

    int32_t eff_w = src_w > 0 ? src_w : 1920;
    int32_t eff_h = src_h > 0 ? src_h : 1080;
    int32_t px  = rosie_remote_norm_to_px(in->x_norm,  src_x, eff_w);
    int32_t py  = rosie_remote_norm_to_px(in->y_norm,  src_y, eff_h);
    int32_t px2 = rosie_remote_norm_to_px(in->x2_norm, src_x, eff_w);
    int32_t py2 = rosie_remote_norm_to_px(in->y2_norm, src_y, eff_h);

    switch ((VwpRemoteInputKind)in->kind) {
    case VWP_RINPUT_MOVE:
        if (src_x == 0 && src_y == 0 && inp->move_norm) {
            return inp->move_norm(in->x_norm, in->y_norm);
        }
        return inp->click ? inp->click(px, py, 0, false) : false;
    case VWP_RINPUT_CLICK: {
        int btn = (in->button >= 1u && in->button <= 3u) ? (int)in->button : 1;
        return inp->click ? inp->click(px, py, btn, false) : false;
    }
    case VWP_RINPUT_POINTER_DOWN: {
        int btn = (in->button >= 1u && in->button <= 3u) ? (int)in->button : 1;
        if (inp->pointer_btn) return inp->pointer_btn(px, py, btn, true);
        return inp->click ? inp->click(px, py, 0, false) : false;
    }
    case VWP_RINPUT_POINTER_UP: {
        int btn = (in->button >= 1u && in->button <= 3u) ? (int)in->button : 1;
        if (inp->pointer_btn) return inp->pointer_btn(px, py, btn, false);
        return true;
    }
    case VWP_RINPUT_DBLCLICK:
        return inp->click ? inp->click(px, py, 1, true) : false;
    case VWP_RINPUT_RIGHTCLICK:
        return inp->click ? inp->click(px, py, 3, false) : false;
    case VWP_RINPUT_DRAG:
        return inp->drag ? inp->drag(px, py, px2, py2, 180u) : false;
    case VWP_RINPUT_SCROLL:
        return inp->scroll ? inp->scroll(px, py, (int32_t)in->dx, (int32_t)in->dy) : false;
    case VWP_RINPUT_TYPE_UTF8:
        return (inp->type_utf8 && in->text[0]) ? inp->type_utf8(in->text) : false;
    case VWP_RINPUT_KEY_COMBO:
        return (inp->key_combo && in->text[0]) ? inp->key_combo(in->text) : false;
    case VWP_RINPUT_FOCUS_WIN:
        if (in->text[0]) {
            char arg[160];
            snprintf(arg, sizeof(arg), "class:%s", in->text);
            const char *argv[] = { "hyprctl", "dispatch", "focuswindow", arg, NULL };
            return g_spawn_sync(NULL, (char **)argv, NULL,
                                G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                NULL, NULL, NULL, NULL, NULL, NULL) == TRUE;
        }
        return false;
    case VWP_RINPUT_RELEASE_ALL:
        if (inp->release_all) inp->release_all();
        return true;
    default:
        return false;
    }
}

size_t rosie_linux_agent_meeting_vault_context(RosieLinuxAgent *la,
                                               const char      *meeting_id,
                                               char            *out,
                                               size_t           out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!la || !la->vault_store_ready || !meeting_id || !*meeting_id) return 0u;
    RosieAuthzCtx authz;
    rpc_make_owner_authz(la, &authz);
    return rosie_vault_format_meeting_context(&la->vault_store, &authz, meeting_id, out, out_cap);
}

/* ---------- Milestone 52+54: Deterministic Hybrid Workflow Host & Native Crop Picker ---------- */

typedef struct {
    RosieLinuxAgent *la;
    int              slot_idx;
} WfExecCtx;

static RosieLinuxAgent *wf_ctx_agent(void *ctx) {
    WfExecCtx *ec = (WfExecCtx *)ctx;
    return ec ? ec->la : NULL;
}

static bool wf_is_cancelled(void *ctx) {
    WfExecCtx *ec = (WfExecCtx *)ctx;
    if (!ec || !ec->la || ec->slot_idx < 0 || ec->slot_idx >= WF_MAX_ACTIVE_SLOTS) return false;
    return atomic_load(&ec->la->active_wfs[ec->slot_idx].cancel_req);
}

static bool wf_get_window_rect(void *ctx, const char *app_id_opt, RosieCuRect *rect_out) {
    (void)ctx;
    if (!rect_out) return false;
    memset(rect_out, 0, sizeof(*rect_out));
    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    bool ok = false;
    if (wctx.has_rect && wctx.w > 0 && wctx.h > 0) {
        bool cls_ok = true;
        if (app_id_opt && *app_id_opt && wctx.app_class && *wctx.app_class) {
            char *cl = rosie_utf8_tolower(wctx.app_class);
            char *al = rosie_utf8_tolower(app_id_opt);
            cls_ok = (cl && al && (strstr(cl, al) != NULL || strstr(al, cl) != NULL));
            free(cl);
            free(al);
        }
        if (cls_ok) {
            rect_out->x = wctx.x;
            rect_out->y = wctx.y;
            rect_out->w = wctx.w;
            rect_out->h = wctx.h;
            ok = true;
        }
    }
    vox_compositor_clear(&wctx);
    return ok;
}

static bool wf_is_user_busy(void *ctx) {
    (void)ctx;
    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    bool busy = wctx.fullscreen;
    vox_compositor_clear(&wctx);
    return busy;
}

static bool wf_bg_tab(void *ctx, const char *url, bool reuse, int32_t *tab_id_out, int timeout_ms) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    return la && la->bridge && rosie_cu_bridge_connected(la->bridge) &&
           rosie_cu_bridge_bg_tab(la->bridge, url, reuse, tab_id_out, timeout_ms);
}

static bool wf_browser_close_tab(void *ctx, int32_t tab_id, int timeout_ms) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    return la && la->bridge && rosie_cu_bridge_close_tab_id(la->bridge, tab_id, timeout_ms);
}

static bool wf_browser_click(void *ctx, int32_t tab_id, const RosieSemanticAnchor *a, int timeout_ms) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    return la && la->bridge && rosie_cu_bridge_anchor_click(la->bridge, tab_id, a, timeout_ms);
}

static bool wf_browser_type(void *ctx, int32_t tab_id, const RosieSemanticAnchor *a,
                            const char *text, bool submit, int timeout_ms) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    return la && la->bridge && rosie_cu_bridge_anchor_type(la->bridge, tab_id, a, text, submit, timeout_ms);
}

static bool wf_browser_key(void *ctx, int32_t tab_id, const RosieSemanticAnchor *aopt,
                           const char *key, int timeout_ms) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    return la && la->bridge && rosie_cu_bridge_anchor_key(la->bridge, tab_id, aopt, key, timeout_ms);
}

static bool wf_browser_scroll(void *ctx, int32_t tab_id, int32_t dy, int timeout_ms) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    return la && la->bridge && rosie_cu_bridge_scroll_tab(la->bridge, tab_id, dy, timeout_ms);
}

static bool wf_browser_navigate(void *ctx, int32_t tab_id, const char *url, int timeout_ms) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    return la && la->bridge && rosie_cu_bridge_navigate_tab(la->bridge, tab_id, url, timeout_ms);
}

static bool wf_browser_extract(void *ctx, int32_t tab_id, const RosieSemanticAnchor *aopt,
                               char *out, size_t out_cap, int timeout_ms) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    if (!la || !la->bridge || !out || out_cap == 0u) return false;
    out[0] = '\0';
    if (agent_active_window_is_sensitive(NULL, 0u)) return false;
    return rosie_cu_bridge_anchor_extract(la->bridge, tab_id, aopt, out, out_cap, timeout_ms);
}

static bool wf_browser_wait_calm(void *ctx, int32_t tab_id, const char *needle_opt,
                                 int quiet_ms, int timeout_ms) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    return la && la->bridge && rosie_cu_bridge_wait_calm(la->bridge, tab_id, needle_opt, quiet_ms, timeout_ms);
}

static bool wf_heal_browser_anchor(void *ctx, int32_t tab_id, const char *fallback_intent,
                                   RosieSemanticAnchor *healed_out) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    if (!la || !la->bridge || !fallback_intent || !*fallback_intent || !healed_out) return false;
    RosieSceneGraph *sc = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
    if (!sc) return false;
    bool obs = rosie_cu_bridge_observe_tab(la->bridge, tab_id, sc, 2000);
    if (!obs || sc->n_nodes == 0u) { free(sc); return false; }

    RosieStr prompt;
    rosie_str_init(&prompt, 1536u);
    rosie_str_append_fmt(&prompt, "TARGET_INTENT: %s\nLIVE_ELEMENTS:\n", fallback_intent);
    uint32_t lim = sc->n_nodes < 48u ? sc->n_nodes : 48u;
    for (uint32_t i = 0u; i < lim; i++) {
        const RosieSceneNode *n = &sc->nodes[i];
        rosie_str_append_fmt(&prompt, "  [%u] role=%d editable=%d label=\"%.80s\"\n",
                             i + 1u, (int)n->role,
                             (n->state_flags & ROSIE_UI_STATE_EDITABLE) ? 1 : 0, n->label);
    }
    static const char *const k_heal_sys =
        "You are Rosie's workflow self-healer. Pick the SINGLE element index [1..N] that best matches "
        "TARGET_INTENT. Reply ONLY with the integer index (or 0 if absent).";

    char raw[64] = "";
    bool ok_llm = lx_ask_text_only(la, k_heal_sys, prompt.data ? prompt.data : "", 48, raw, sizeof(raw));
    rosie_str_clear(&prompt);
    if (!ok_llm) { free(sc); return false; }

    const char *p = raw;
    while (*p && !(*p >= '0' && *p <= '9')) p++;
    long idx = (*p) ? strtol(p, NULL, 10) : 0;
    if (idx < 1 || (uint32_t)idx > lim) { free(sc); return false; }

    const RosieSceneNode *hit = &sc->nodes[idx - 1];
    memset(healed_out, 0, sizeof(*healed_out));
    switch (hit->role) {
        case ROSIE_ROLE_TEXT_INPUT: rosie_strlcpy(healed_out->role, "textbox", sizeof(healed_out->role)); break;
        case ROSIE_ROLE_BUTTON:     rosie_strlcpy(healed_out->role, "button",  sizeof(healed_out->role)); break;
        case ROSIE_ROLE_LINK:       rosie_strlcpy(healed_out->role, "link",    sizeof(healed_out->role)); break;
        case ROSIE_ROLE_TAB:        rosie_strlcpy(healed_out->role, "tab",     sizeof(healed_out->role)); break;
        default:                    break;
    }
    if (hit->label[0]) rosie_strlcpy(healed_out->aria_label, hit->label, sizeof(healed_out->aria_label));
    healed_out->contenteditable = ((hit->state_flags & ROSIE_UI_STATE_EDITABLE) != 0u);
    rosie_strlcpy(healed_out->fallback_intent, fallback_intent, sizeof(healed_out->fallback_intent));
    free(sc);
    return rosie_wf_semantic_anchor_valid(healed_out);
}

static bool wf_focus_or_open_app(void *ctx, const char *app_id, const char *cmd_opt) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    if (app_id && *app_id && lx_focus_window(la, app_id)) {
        rosie_sleep_ms(180);
        return true;
    }
    if (cmd_opt && *cmd_opt && lx_open_app(la, cmd_opt)) {
        rosie_sleep_ms(900);
        return true;
    }
    return false;
}

static bool wf_capture_rgb(void *ctx, uint8_t **rgb_out, int32_t *w_out, int32_t *h_out) {
    return capture_rgb_veiled(wf_ctx_agent(ctx), rgb_out, w_out, h_out);
}

static bool wf_ocr_find_label(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                              const char *label, int32_t *cx_out, int32_t *cy_out) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    RosieCuTextAnchor anchors[4];
    size_t n = lx_find_text_anchors(la, rgb, w, h, label, anchors, 4u);
    if (n == 0u || anchors[0].score < 6.5f) return false;
    *cx_out = (int32_t)(anchors[0].cx + 0.5f);
    *cy_out = (int32_t)(anchors[0].cy + 0.5f);
    return true;
}

static bool wf_ocr_read_rect_la(RosieLinuxAgent *la, const uint8_t *rgb, int32_t w, int32_t h,
                                RosieCuRect rect, char *out, size_t out_cap) {
    if (!la || !rgb || !out || out_cap == 0u) return false;
    out[0] = '\0';
    RosieSceneGraph *sc = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
    if (!sc) return false;
    uint32_t n = 0u;
    pthread_mutex_lock(&la->ocr_mu);
    ensure_ocr_init_locked(la);
    if (la->ocr && la->ocr_be && la->ocr_be->extract_roi) {
        n = la->ocr_be->extract_roi(la->ocr, rgb, w, h, w * 3, rect, sc);
    }
    pthread_mutex_unlock(&la->ocr_mu);
    RosieStr acc;
    rosie_str_init(&acc, 256u);
    for (uint32_t i = 0u; i < sc->n_nodes; i++) {
        if (!sc->nodes[i].label[0]) continue;
        if (acc.len > 0u) rosie_str_append_char(&acc, ' ');
        rosie_str_append(&acc, sc->nodes[i].label);
    }
    rosie_strlcpy(out, acc.data ? acc.data : "", out_cap);
    rosie_str_clear(&acc);
    free(sc);
    return n > 0u && out[0] != '\0';
}

static bool wf_ocr_read_rect(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                             RosieCuRect rect, char *out, size_t out_cap) {
    return wf_ocr_read_rect_la(wf_ctx_agent(ctx), rgb, w, h, rect, out, out_cap);
}

static bool wf_vision_ground(void *ctx, const char *intent, int32_t *cx_out, int32_t *cy_out) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    return la && lx_visual_ground(la, intent, cx_out, cy_out);
}

static bool wf_native_click(void *ctx, int32_t x, int32_t y) {
    (void)ctx;
    const RosieCuInputBackend *in = rosie_cu_input_backend();
    return in && in->click && in->click(x, y, 1, false);
}

static bool wf_native_type(void *ctx, const char *text, bool submit) {
    (void)ctx;
    const RosieCuInputBackend *in = rosie_cu_input_backend();
    if (!in || !in->type_utf8 || !in->type_utf8(text ? text : "")) return false;
    if (submit && in->key_combo) {
        rosie_sleep_ms(60);
        (void)in->key_combo("Return");
    }
    return true;
}

static bool wf_native_key(void *ctx, const char *combo) {
    (void)ctx;
    const RosieCuInputBackend *in = rosie_cu_input_backend();
    return in && in->key_combo && in->key_combo(combo);
}

static bool wf_native_scroll(void *ctx, int32_t dy) {
    (void)ctx;
    const RosieCuInputBackend *in = rosie_cu_input_backend();
    return in && in->scroll && in->scroll(640, 400, 0, dy);
}

static bool wf_think_local(void *ctx, const char *prompt, char *out, size_t out_cap) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    if (!la || !prompt || !out || out_cap == 0u) return false;
    static const char *const k_wf_think_sys =
        "You are a bounded step inside a deterministic Rosie workflow. Answer the prompt directly, "
        "concisely, and with plain text only (no markdown fences, no commentary).";
    return lx_ask_text_only(la, k_wf_think_sys, prompt, 380, out, out_cap);
}

/* Stuck-Step Vision/Brain Escalator for Linux Host:
 *   - Browser BG Lane: inspects live background `tab_id` DOM elements + visible text (0 focus steal,
 *     0 desktop screenshot!) and asks Dynamic Brain (`Qwen3.5-9B`) to diagnose any modal/login wall.
 *   - Native Desktop Lane: captures a clean veiled screenshot (Rosie invisible!) + PP-OCRv4 text and
 *     calls shared `lx_ask_multimodal_vision()`! */
static bool wf_diagnose_stuck_step(void *ctx, bool is_browser, int32_t tab_id,
                                   const char *sys_prompt, const char *user_prompt,
                                   char *raw_json_out, size_t raw_cap) {
    RosieLinuxAgent *la = wf_ctx_agent(ctx);
    if (!la || !sys_prompt || !user_prompt || !raw_json_out || raw_cap == 0u) return false;
    raw_json_out[0] = '\0';

    if (is_browser) {
        if (agent_active_window_is_sensitive(NULL, 0u)) return false;
        RosieStr enriched;
        rosie_str_init(&enriched, 2400u);
        rosie_str_append(&enriched, user_prompt);
        if (la->bridge && rosie_cu_bridge_connected(la->bridge)) {
            bool sens_tab = false;
            RosieSceneGraph *sc = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
            if (sc && rosie_cu_bridge_observe_tab(la->bridge, tab_id, sc, 2000)) {
                if (agent_url_is_sensitive(sc->url) ||
                    rosie_privacy_is_sensitive_window("browser", sc->title, NULL, 0u)) {
                    sens_tab = true;
                } else {
                    rosie_str_append_fmt(&enriched, "\nTAB_URL: %.180s\nTAB_TITLE: %.120s\nLIVE_ELEMENTS:\n",
                                         sc->url, sc->title);
                    uint32_t lim = sc->n_nodes < 36u ? sc->n_nodes : 36u;
                    for (uint32_t i = 0u; i < lim; i++) {
                        rosie_str_append_fmt(&enriched, "  - role=%d label=\"%.72s\"\n",
                                             (int)sc->nodes[i].role, sc->nodes[i].label);
                    }
                }
            }
            free(sc);
            if (sens_tab) {
                rosie_str_clear(&enriched);
                return false;
            }
            char page_txt[700] = "";
            if (rosie_cu_bridge_anchor_extract(la->bridge, tab_id, NULL, page_txt, sizeof(page_txt), 1500) &&
                page_txt[0]) {
                rosie_str_append_fmt(&enriched, "VISIBLE_TEXT:\n%.650s\n", page_txt);
            }
        }
        bool ok = lx_ask_text_only(la, sys_prompt, enriched.data ? enriched.data : user_prompt,
                                   260, raw_json_out, raw_cap);
        rosie_str_clear(&enriched);
        return ok;
    }

    /* Native Lane: veiled full-screen visual capture + PP-OCRv4 context -> unified Multimodal Vision! */
    uint8_t *rgb = NULL;
    int32_t W = 0, H = 0;
    if (!capture_rgb_veiled(la, &rgb, &W, &H) || !rgb || W <= 0 || H <= 0) {
        return lx_ask_text_only(la, sys_prompt, user_prompt, 260, raw_json_out, raw_cap);
    }

    char ocr_snippet[700] = "";
    (void)wf_ocr_read_rect_la(la, rgb, W, H, (RosieCuRect){ 0, 0, W, H }, ocr_snippet, sizeof(ocr_snippet));
    RosieStr enriched;
    rosie_str_init(&enriched, 2048u);
    rosie_str_append(&enriched, user_prompt);
    if (ocr_snippet[0]) {
        rosie_str_append_fmt(&enriched, "\nVISIBLE_SCREEN_OCR:\n%.650s\n", ocr_snippet);
    }

    VoxConfig cfg_copy;
    agent_clone_config(la, &cfg_copy);

    bool ok = lx_ask_multimodal_vision(la, &cfg_copy, rgb, W, H, 0, 0, 1280,
                                       sys_prompt, enriched.data ? enriched.data : user_prompt,
                                       0.0f, 260, raw_json_out, raw_cap, NULL);
    vox_config_clear(&cfg_copy);
    free(rgb);
    if (!ok) {
        ok = lx_ask_text_only(la, sys_prompt, enriched.data ? enriched.data : user_prompt,
                              260, raw_json_out, raw_cap);
    }
    rosie_str_clear(&enriched);
    return ok && raw_json_out[0] != '\0';
}

static void wf_sleep_ms(void *ctx, uint32_t ms) {
    uint32_t left = ms;
    while (left > 0u) {
        if (wf_is_cancelled(ctx)) break;
        uint32_t step = left > 50u ? 50u : left;
        rosie_sleep_ms((int)step);
        left -= step;
    }
}

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    bool            answered;
    bool            approved;
    bool            abandoned;
} WfGateWait;

static void on_wf_gate_notif(uint32_t notif_id, const char *action_id, void *user) {
    (void)notif_id;
    WfGateWait *gw = (WfGateWait *)user;
    if (!gw || !action_id) return;
    pthread_mutex_lock(&gw->mu);
    gw->approved = (strcmp(action_id, "wf_approve") == 0);
    gw->answered = true;
    bool should_free = gw->abandoned;
    pthread_cond_broadcast(&gw->cv);
    pthread_mutex_unlock(&gw->mu);
    if (should_free) {
        pthread_cond_destroy(&gw->cv);
        pthread_mutex_destroy(&gw->mu);
        free(gw);
    }
}

static bool wf_confirm_gate(void *ctx, const char *prompt) {
    const RosieOsServices *os = rosie_os_services();
    if (!os || !os->notify_send) return false;

    WfGateWait *gw = (WfGateWait *)calloc(1u, sizeof(WfGateWait));
    if (!gw) return false;
    pthread_mutex_init(&gw->mu, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&gw->cv, &attr);
    pthread_condattr_destroy(&attr);

    RosieNotifyAction acts[2] = {
        { .id = "wf_approve", .label = "Approve" },
        { .id = "wf_deny",    .label = "Skip / Cancel" },
    };
    uint32_t nid = os->notify_send("Rosie Workflow Approval",
                                   prompt ? prompt : "Approve workflow step?",
                                   ROSIE_NOTIFY_CRITICAL, acts, 2u, on_wf_gate_notif, gw);
    if (nid == 0u) {
        pthread_cond_destroy(&gw->cv);
        pthread_mutex_destroy(&gw->mu);
        free(gw);
        return false;
    }

    struct timespec start_ts;
    clock_gettime(CLOCK_MONOTONIC, &start_ts);
    int64_t end_ms = (int64_t)start_ts.tv_sec * 1000LL + (int64_t)(start_ts.tv_nsec / 1000000L) + 60000LL;

    pthread_mutex_lock(&gw->mu);
    while (!gw->answered) {
        if (wf_is_cancelled(ctx)) break;
        struct timespec now_ts;
        clock_gettime(CLOCK_MONOTONIC, &now_ts);
        int64_t now_ms = (int64_t)now_ts.tv_sec * 1000LL + (int64_t)(now_ts.tv_nsec / 1000000L);
        if (now_ms >= end_ms) break;
        int64_t slice_ms = end_ms - now_ms;
        if (slice_ms > 250LL) slice_ms = 250LL;
        struct timespec wait_ts = now_ts;
        wait_ts.tv_sec  += (time_t)(slice_ms / 1000LL);
        wait_ts.tv_nsec += (long)((slice_ms % 1000LL) * 1000000LL);
        if (wait_ts.tv_nsec >= 1000000000L) {
            wait_ts.tv_sec += 1;
            wait_ts.tv_nsec -= 1000000000L;
        }
        (void)pthread_cond_timedwait(&gw->cv, &gw->mu, &wait_ts);
    }
    bool ok = gw->answered && gw->approved;
    bool free_now = gw->answered;
    if (!free_now) gw->abandoned = true;
    pthread_mutex_unlock(&gw->mu);

    if (nid && os->notify_close) os->notify_close(nid);
    if (free_now) {
        pthread_cond_destroy(&gw->cv);
        pthread_mutex_destroy(&gw->mu);
        free(gw);
    }
    return ok;
}

static void write_workflow_report_json(const RosieWorkflow *wf, const RosieWorkflowRunReport *rep) {
    const char *rt = g_get_user_runtime_dir();
    if (!rt || !*rt || !wf || !rep) return;
    g_autofree char *rdir = g_build_filename(rt, "rosie", NULL);
    g_mkdir_with_parents(rdir, 0700);
    (void)chmod(rdir, 0700);
    g_autofree char *jpath = g_build_filename(rdir, "workflow_status.json", NULL);

    char red_summary[320] = "";
    agent_redact_snippet(rep->summary, red_summary, sizeof(red_summary));

    RosieStr js;
    rosie_str_init(&js, 1024u);
    rosie_str_append(&js, "{\"workflow\":\"");
    rosie_json_append_escaped(&js, wf->name);
    rosie_str_append(&js, "\",\"slug\":\"");
    rosie_json_append_escaped(&js, wf->slug);
    rosie_str_append_fmt(&js, "\",\"lane\":\"%s\",\"status\":\"%s\",\"steps_executed\":%u,"
                         "\"steps_total\":%u,\"steps_healed\":%u,\"steps_recovered\":%u,"
                         "\"resumed_from_step\":%u,\"retries_used\":%u,\"tabs_closed\":%u,"
                         "\"dedupe_skipped\":%s,\"total_ms\":%u,\"summary\":\"",
                         rosie_workflow_lane_name(wf->lane),
                         rosie_workflow_status_name(rep->status),
                         rep->steps_executed, wf->n_steps, rep->steps_healed,
                         rep->steps_recovered, rep->resumed_from_step,
                         rep->retries_used, rep->tabs_closed,
                         rep->dedupe_skipped ? "true" : "false", rep->total_ms);
    rosie_json_append_escaped(&js, red_summary);
    rosie_str_append(&js, "\",\"steps\":[");
    for (uint32_t i = 0u; i < rep->log_count; i++) {
        if (i > 0u) rosie_str_append_char(&js, ',');
        char red_note[192] = "";
        agent_redact_snippet(rep->log[i].note, red_note, sizeof(red_note));
        rosie_str_append_fmt(&js, "{\"id\":\"");
        rosie_json_append_escaped(&js, rep->log[i].step_id);
        rosie_str_append(&js, "\",\"tier\":\"");
        rosie_json_append_escaped(&js, rep->log[i].tier);
        rosie_str_append_fmt(&js, "\",\"ok\":%s,\"healed\":%s,\"ms\":%u,\"note\":\"",
                             rep->log[i].ok ? "true" : "false",
                             rep->log[i].healed ? "true" : "false",
                             rep->log[i].elapsed_ms);
        rosie_json_append_escaped(&js, red_note);
        rosie_str_append(&js, "\"}");
    }
    rosie_str_append(&js, "]}\n");
    (void)rosie_fs_write_atomic_mode(jpath, js.data ? js.data : "{}", js.len, 0600u);
    rosie_str_clear(&js);
}

typedef struct {
    RosieLinuxAgent *la;
    RosieWorkflow    wf;
    int              slot_idx;
    bool             dry_run;
    bool             triggered_by_schedule;
    bool             resume_from_checkpoint;
} WfRunJob;

static void wf_reap_finished_slots(RosieLinuxAgent *la) {
    if (!la) return;
    pthread_t to_join[WF_MAX_ACTIVE_SLOTS];
    size_t n_join = 0u;
    pthread_mutex_lock(&la->wf_mu);
    for (int i = 0; i < WF_MAX_ACTIVE_SLOTS; i++) {
        if (la->active_wfs[i].thread_spawned && atomic_load(&la->active_wfs[i].finished)) {
            to_join[n_join++] = la->active_wfs[i].th;
            la->active_wfs[i].thread_spawned = false;
            la->active_wfs[i].active = false;
            la->active_wfs[i].slug[0] = '\0';
            atomic_store(&la->active_wfs[i].finished, false);
            atomic_store(&la->active_wfs[i].cancel_req, false);
        }
    }
    pthread_mutex_unlock(&la->wf_mu);
    for (size_t i = 0u; i < n_join; i++) {
        (void)pthread_join(to_join[i], NULL);
    }
}

static void wf_join_all_slots(RosieLinuxAgent *la) {
    if (!la) return;
    pthread_t to_join[WF_MAX_ACTIVE_SLOTS];
    size_t n_join = 0u;
    pthread_mutex_lock(&la->wf_mu);
    for (int i = 0; i < WF_MAX_ACTIVE_SLOTS; i++) {
        if (la->active_wfs[i].thread_spawned) {
            atomic_store(&la->active_wfs[i].cancel_req, true);
            to_join[n_join++] = la->active_wfs[i].th;
            la->active_wfs[i].thread_spawned = false;
            la->active_wfs[i].active = false;
            la->active_wfs[i].slug[0] = '\0';
            atomic_store(&la->active_wfs[i].finished, false);
        }
    }
    pthread_mutex_unlock(&la->wf_mu);
    for (size_t i = 0u; i < n_join; i++) {
        (void)pthread_join(to_join[i], NULL);
    }
}

static void wf_release_slot(RosieLinuxAgent *la, int slot_idx, bool mark_finished_only) {
    if (!la || slot_idx < 0 || slot_idx >= WF_MAX_ACTIVE_SLOTS) return;
    pthread_mutex_lock(&la->wf_mu);
    la->active_wfs[slot_idx].active = false;
    la->active_wfs[slot_idx].slug[0] = '\0';
    atomic_store(&la->active_wfs[slot_idx].cancel_req, false);
    if (mark_finished_only) {
        atomic_store(&la->active_wfs[slot_idx].finished, true);
    } else {
        la->active_wfs[slot_idx].thread_spawned = false;
        atomic_store(&la->active_wfs[slot_idx].finished, false);
    }
    pthread_mutex_unlock(&la->wf_mu);
}

static int wf_acquire_slot(RosieLinuxAgent *la, const char *slug) {
    if (!la || !slug || !*slug || atomic_load(&la->shutting_down)) return -1;
    wf_reap_finished_slots(la);
    pthread_mutex_lock(&la->wf_mu);
    if (atomic_load(&la->shutting_down)) {
        pthread_mutex_unlock(&la->wf_mu);
        return -1;
    }
    int free_idx = -1;
    for (int i = 0; i < WF_MAX_ACTIVE_SLOTS; i++) {
        if (la->active_wfs[i].active) {
            if (rosie_str_ieq(la->active_wfs[i].slug, slug)) {
                pthread_mutex_unlock(&la->wf_mu);
                return -2; /* already running */
            }
        } else if (!la->active_wfs[i].thread_spawned && free_idx < 0) {
            free_idx = i;
        }
    }
    if (free_idx >= 0) {
        la->active_wfs[free_idx].active = true;
        la->active_wfs[free_idx].thread_spawned = false;
        atomic_store(&la->active_wfs[free_idx].finished, false);
        rosie_strlcpy(la->active_wfs[free_idx].slug, slug, sizeof(la->active_wfs[free_idx].slug));
        atomic_store(&la->active_wfs[free_idx].cancel_req, false);
    }
    pthread_mutex_unlock(&la->wf_mu);
    return free_idx;
}

static void *wf_runner_thread(void *arg) {
    WfRunJob *job = (WfRunJob *)arg;
    if (!job || !job->la) { free(job); return NULL; }

    static const RosieWorkflowHost k_lx_wf_host = {
        .name                = "linux-workflow-host",
        .is_user_busy        = wf_is_user_busy,
        .is_cancelled        = wf_is_cancelled,
        .bg_tab              = wf_bg_tab,
        .browser_close_tab   = wf_browser_close_tab,
        .browser_click       = wf_browser_click,
        .browser_type        = wf_browser_type,
        .browser_key         = wf_browser_key,
        .browser_scroll      = wf_browser_scroll,
        .browser_navigate    = wf_browser_navigate,
        .browser_extract     = wf_browser_extract,
        .browser_wait_calm   = wf_browser_wait_calm,
        .heal_browser_anchor = wf_heal_browser_anchor,
        .focus_or_open_app   = wf_focus_or_open_app,
        .get_window_rect     = wf_get_window_rect,
        .capture_rgb         = wf_capture_rgb,
        .ocr_find_label      = wf_ocr_find_label,
        .ocr_read_rect       = wf_ocr_read_rect,
        .vision_ground       = wf_vision_ground,
        .native_click        = wf_native_click,
        .native_type         = wf_native_type,
        .native_key          = wf_native_key,
        .native_scroll       = wf_native_scroll,
        .sleep_ms            = wf_sleep_ms,
        .think_local         = wf_think_local,
        .diagnose_stuck_step = wf_diagnose_stuck_step,
        .confirm_gate        = wf_confirm_gate,
    };

    WfExecCtx exec_ctx = { .la = job->la, .slot_idx = job->slot_idx };
    RosieWorkflowRunOpts opts = {
        .triggered_by_schedule  = job->triggered_by_schedule,
        .dry_run                = job->dry_run,
        .persist_healed         = true,
        .resume_from_checkpoint = job->resume_from_checkpoint,
    };
    RosieWorkflowRunReport *rep = (RosieWorkflowRunReport *)calloc(1u, sizeof(RosieWorkflowRunReport));
    if (rep) {
        (void)rosie_workflow_run(&job->wf, &k_lx_wf_host, &exec_ctx, &opts, NULL, rep);
        write_workflow_report_json(&job->wf, rep);
        char red_sum[256] = "";
        agent_redact_snippet(rep->summary, red_sum, sizeof(red_sum));
        fprintf(stderr, "rosie-workflow: %s\n", red_sum);
        fflush(stderr);
        if (rep->status != ROSIE_WF_STATUS_STOPPED_QUIETLY && !atomic_load(&job->la->shutting_down)) {
            bool urgent = (rep->status == ROSIE_WF_STATUS_FAILED ||
                           rep->status == ROSIE_WF_STATUS_NEEDS_USER ||
                           rep->status == ROSIE_WF_STATUS_CIRCUIT_OPEN);
            const char *title =
                (rep->status == ROSIE_WF_STATUS_NEEDS_USER)   ? "Rosie Workflow Needs Attention" :
                (rep->status == ROSIE_WF_STATUS_CIRCUIT_OPEN) ? "Rosie Workflow Paused (Circuit Open)" :
                "Rosie Workflow";
            lx_notify_user(job->la, title, red_sum, urgent, false);
        }
        free(rep);
    }
    wf_release_slot(job->la, job->slot_idx, true);
    free(job);
    return NULL;
}

static bool spawn_workflow_run(RosieLinuxAgent *la, const char *name_or_slug,
                               bool dry_run, bool triggered_by_schedule,
                               bool resume_from_checkpoint) {
    if (!la || !name_or_slug || !*name_or_slug || atomic_load(&la->shutting_down)) return false;
    char *wdir = rosie_workflow_default_dir();
    if (!wdir) return false;
    RosieWorkflowStore *store = (RosieWorkflowStore *)calloc(1u, sizeof(RosieWorkflowStore));
    if (!store) { free(wdir); return false; }
    (void)rosie_workflow_load_dir(store, wdir);
    free(wdir);
    const RosieWorkflow *found = rosie_workflow_find(store, name_or_slug);
    if (!found) { free(store); return false; }

    int slot = wf_acquire_slot(la, found->slug);
    if (slot < 0) {
        if (slot == -2) {
            RosieWorkflowRunReport rep;
            memset(&rep, 0, sizeof(rep));
            rep.status = ROSIE_WF_STATUS_ALREADY_RUNNING;
            snprintf(rep.summary, sizeof(rep.summary),
                     "Workflow \"%.64s\" is already running (skipped overlapping trigger).", found->name);
            write_workflow_report_json(found, &rep);
            fprintf(stderr, "rosie-workflow: %s\n", rep.summary);
            fflush(stderr);
        }
        free(store);
        return false;
    }

    WfRunJob *job = (WfRunJob *)calloc(1u, sizeof(WfRunJob));
    if (!job) { wf_release_slot(la, slot, false); free(store); return false; }
    job->la = la;
    job->wf = *found;
    job->slot_idx = slot;
    job->dry_run = dry_run;
    job->triggered_by_schedule = triggered_by_schedule;
    job->resume_from_checkpoint = resume_from_checkpoint;
    free(store);

    pthread_mutex_lock(&la->wf_mu);
    bool ok = !atomic_load(&la->shutting_down) &&
              (pthread_create(&la->active_wfs[slot].th, NULL, wf_runner_thread, job) == 0);
    if (ok) {
        la->active_wfs[slot].thread_spawned = true;
    }
    pthread_mutex_unlock(&la->wf_mu);
    if (!ok) {
        wf_release_slot(la, slot, false);
        free(job);
    }
    return ok;
}

bool rosie_linux_agent_run_workflow(RosieLinuxAgent *la, const char *name_or_slug,
                                    bool dry_run, bool triggered_by_schedule) {
    return spawn_workflow_run(la, name_or_slug, dry_run, triggered_by_schedule, false);
}

bool rosie_linux_agent_resume_workflow(RosieLinuxAgent *la, const char *name_or_slug) {
    return spawn_workflow_run(la, name_or_slug, false, false, true);
}

uint32_t rosie_linux_agent_stop_workflow(RosieLinuxAgent *la, const char *name_or_slug_opt) {
    if (!la) return 0u;
    uint32_t stopped = 0u;
    pthread_mutex_lock(&la->wf_mu);
    for (int i = 0; i < WF_MAX_ACTIVE_SLOTS; i++) {
        if (!la->active_wfs[i].active) continue;
        if (!name_or_slug_opt || !*name_or_slug_opt ||
            rosie_str_ieq(la->active_wfs[i].slug, name_or_slug_opt)) {
            atomic_store(&la->active_wfs[i].cancel_req, true);
            stopped++;
        }
    }
    pthread_mutex_unlock(&la->wf_mu);
    return stopped;
}

typedef struct {
    RosieLinuxAgent *la;
    bool             is_web;
    char             prompt[160];
    char             out_path[512];
} WfPickJob;

/* Synchronous Native Screenshot Crop-Anchor Picker (shared by CLI picker & Voice Workflow Studio):
 * 1) Capture focused app metadata + live window bounding box (for window-relative coords!)
 * 2) Let user drag a crisp Wild-Rose selection rectangle with `slurp` (Wayland) or `slop` (X11)
 * 3) Extract PP-OCRv4 text inside crop + compute resolution-independent dHash64! */
static bool wf_pick_native_anchor_sync(RosieLinuxAgent *la, const char *intent,
                                       RosieVisualAnchor *out) {
    if (!la || !out) return false;
    memset(out, 0, sizeof(*out));

    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    RosieCuRect win_rect = { wctx.x, wctx.y, wctx.w, wctx.h };
    bool has_win = (wctx.has_rect && wctx.w > 0 && wctx.h > 0);
    const char *wl_argv[] = {
        "slurp", "-b", "00000044", "-c", "E3576DFF", "-w", "2", "-f", "%x %y %w %h", NULL
    };
    const char *x11_argv[] = {
        "slop", "-c", "0.89,0.34,0.43,0.95", "-b", "2", "-f", "%x %y %w %h", NULL
    };
    int rc = -1;
    g_autofree char *geom = spawn_capture_stdout(vox_compositor_is_x11() ? x11_argv : wl_argv, &rc);
    int cx = 0, cy = 0, cw = 0, ch = 0;
    bool ok = false;
    if (rc == 0 && geom && sscanf(geom, "%d %d %d %d", &cx, &cy, &cw, &ch) == 4 && cw >= 4 && ch >= 4) {
        uint8_t *rgb = NULL;
        int32_t W = 0, H = 0;
        if (capture_rgb_veiled(la, &rgb, &W, &H) && rgb && W > 0 && H > 0) {
            RosieCuRect r = { cx, cy, cw, ch };
            char ocr_lbl[96] = "";
            (void)wf_ocr_read_rect_la(la, rgb, W, H, r, ocr_lbl, sizeof(ocr_lbl));
            int32_t rcx = r.x + r.w / 2;
            int32_t rcy = r.y + r.h / 2;
            bool in_win = has_win &&
                          rcx >= win_rect.x && rcx < win_rect.x + win_rect.w &&
                          rcy >= win_rect.y && rcy < win_rect.y + win_rect.h;
            RosieCuRect frame = in_win ? win_rect : (RosieCuRect){ 0, 0, W, H };
            ok = rosie_wf_visual_build_anchor_in_frame(rgb, W, H, frame, r, in_win,
                                                       wctx.app_class, wctx.title,
                                                       ocr_lbl[0] ? ocr_lbl : NULL,
                                                       (intent && *intent) ? intent : NULL, out);
            free(rgb);
        }
    }
    vox_compositor_clear(&wctx);
    return ok;
}

static void *wf_picker_thread(void *arg) {
    WfPickJob *job = (WfPickJob *)arg;
    if (!job || !job->la) { free(job); return NULL; }
    RosieStr yaml;
    rosie_str_init(&yaml, 512u);
    bool ok = false;

    if (job->is_web) {
        RosieSemanticAnchor a;
        char url[256] = "";
        if (job->la->bridge && rosie_cu_bridge_connected(job->la->bridge) &&
            rosie_cu_bridge_pick_element(job->la->bridge, job->prompt, &a, url, sizeof(url), 45000)) {
            if (job->prompt[0] && !a.fallback_intent[0]) {
                rosie_strlcpy(a.fallback_intent, job->prompt, sizeof(a.fallback_intent));
            }
            rosie_str_append_fmt(&yaml, "# Picked from: %s\nanchor:\n", url[0] ? url : "(active tab)");
            if (a.role[0])            rosie_str_append_fmt(&yaml, "  role: \"%s\"\n", a.role);
            if (a.aria_label[0])      rosie_str_append_fmt(&yaml, "  aria_label: \"%s\"\n", a.aria_label);
            if (a.test_id[0])         rosie_str_append_fmt(&yaml, "  test_id: \"%s\"\n", a.test_id);
            if (a.text_hint[0])       rosie_str_append_fmt(&yaml, "  text_hint: \"%s\"\n", a.text_hint);
            if (a.landmark[0])        rosie_str_append_fmt(&yaml, "  landmark: \"%s\"\n", a.landmark);
            if (a.near_text[0])       rosie_str_append_fmt(&yaml, "  near_text: \"%s\"\n", a.near_text);
            if (a.contenteditable)    rosie_str_append(&yaml, "  contenteditable: true\n");
            if (a.fallback_intent[0]) rosie_str_append_fmt(&yaml, "  fallback_intent: \"%s\"\n", a.fallback_intent);
            ok = true;
        }
    } else {
        RosieVisualAnchor va;
        if (wf_pick_native_anchor_sync(job->la, job->prompt, &va)) {
            char hex[17];
            rosie_wf_hex64_format(va.dhash64, hex);
            rosie_str_append(&yaml, "visual:\n");
            if (va.app_id[0])       rosie_str_append_fmt(&yaml, "  app_id: \"%s\"\n", va.app_id);
            if (va.title_hint[0])   rosie_str_append_fmt(&yaml, "  title_hint: \"%s\"\n", va.title_hint);
            if (va.window_relative) rosie_str_append(&yaml, "  window_relative: true\n");
            rosie_str_append_fmt(&yaml, "  norm_x: %.6f\n  norm_y: %.6f\n  norm_w: %.6f\n  norm_h: %.6f\n",
                                 (double)va.norm_x, (double)va.norm_y, (double)va.norm_w, (double)va.norm_h);
            rosie_str_append_fmt(&yaml, "  dhash64: \"%s\"\n  luma_mean: %u\n  luma_contrast: %u\n",
                                 hex, (unsigned)va.luma_mean, (unsigned)va.luma_contrast);
            if (va.ocr_label[0])    rosie_str_append_fmt(&yaml, "  ocr_label: \"%s\"\n", va.ocr_label);
            if (va.intent[0])       rosie_str_append_fmt(&yaml, "  intent: \"%s\"\n", va.intent);
            ok = true;
        }
    }

    if (job->out_path[0]) {
        const char *payload = ok ? (yaml.data ? yaml.data : "") : "# CANCELLED\n";
        (void)rosie_fs_write_atomic(job->out_path, payload, strlen(payload));
    }
    rosie_str_clear(&yaml);
    free(job);
    return NULL;
}

/* ---------- Milestone 57: Voice-Driven Workflow Studio in Continuous Chat ---------- */

static void chat_speak_live_prompt(RosieLinuxAgent *la, const char *msg) {
    if (!la || !msg || !*msg) return;
    bool silent = false;
    pthread_mutex_lock(&la->identity_mu);
    if (la->has_last_outcome) {
        silent = (la->last_outcome.tts_text_only || la->last_outcome.prefer_silent_display ||
                  la->last_outcome.tts_gain <= 0.001f);
    }
    pthread_mutex_unlock(&la->identity_mu);

    RosieLinuxChatStreamTtsCb tts_cb = NULL;
    void                     *tts_ud = NULL;
    pthread_mutex_lock(&la->chat_mu);
    rosie_chat_set_streaming_preview(&la->chat, msg);
    emit_chat_snapshot_locked(la);
    if (!silent) {
        tts_cb = la->chat_stream_tts_cb;
        tts_ud = la->chat_stream_tts_ud;
    }
    pthread_mutex_unlock(&la->chat_mu);
    if (tts_cb) tts_cb(msg, tts_ud);
}

/* Thin Linux adapter for portable pure-C17 `RosieWfStudioHost` (zero duplicated state logic!) */
static void lx_studio_lock(void *ctx) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    pthread_mutex_lock(&la->wf_mu);
}
static void lx_studio_unlock(void *ctx) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    pthread_mutex_unlock(&la->wf_mu);
}
static bool lx_studio_bridge_connected(void *ctx) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    return la && la->bridge && rosie_cu_bridge_connected(la->bridge);
}
static void lx_studio_speak_cue(void *ctx, const char *cue_text) {
    chat_speak_live_prompt((RosieLinuxAgent *)ctx, cue_text);
}
static bool lx_studio_llm_decide(void *ctx, const char *sys_prompt, const char *user_prompt,
                                 char *raw_out, size_t raw_cap) {
    return lx_decide_next(ctx, sys_prompt, user_prompt, raw_out, raw_cap);
}
static bool lx_studio_pick_web(void *ctx, const char *prompt, RosieSemanticAnchor *anchor_out,
                               char *url_out, size_t url_cap) {
    RosieLinuxAgent *la = (RosieLinuxAgent *)ctx;
    return la && la->bridge &&
           rosie_cu_bridge_pick_element(la->bridge, prompt, anchor_out, url_out, url_cap, 45000);
}
static bool lx_studio_pick_native(void *ctx, const char *prompt, RosieVisualAnchor *visual_out) {
    return wf_pick_native_anchor_sync((RosieLinuxAgent *)ctx, prompt, visual_out);
}
static bool lx_studio_run_workflow(void *ctx, const char *slug, bool dry_run) {
    return rosie_linux_agent_run_workflow((RosieLinuxAgent *)ctx, slug, dry_run, false);
}
static bool lx_studio_resume_workflow(void *ctx, const char *slug) {
    return rosie_linux_agent_resume_workflow((RosieLinuxAgent *)ctx, slug);
}
static uint32_t lx_studio_stop_workflow(void *ctx, const char *slug_or_null) {
    return rosie_linux_agent_stop_workflow((RosieLinuxAgent *)ctx, slug_or_null);
}

static const RosieWfStudioHost k_lx_wf_studio_host = {
    .lock              = lx_studio_lock,
    .unlock            = lx_studio_unlock,
    .bridge_connected  = lx_studio_bridge_connected,
    .speak_cue         = lx_studio_speak_cue,
    .llm_decide        = lx_studio_llm_decide,
    .pick_web          = lx_studio_pick_web,
    .pick_native       = lx_studio_pick_native,
    .run_workflow      = lx_studio_run_workflow,
    .resume_workflow   = lx_studio_resume_workflow,
    .stop_workflow     = lx_studio_stop_workflow,
    .workflows_dir_opt = NULL,
};

static bool wf_try_chat_preroute(RosieLinuxAgent *la, const char *user_utterance,
                                 const char *lang, RosieChatReply *reply_out) {
    if (!la || !user_utterance || !*user_utterance || !reply_out) return false;
    return rosie_wf_studio_handle_utterance(&la->wf_builder, &k_lx_wf_studio_host, la,
                                            user_utterance, lang,
                                            reply_out->say, sizeof(reply_out->say));
}

static bool wf_handle_llm_op(RosieLinuxAgent *la, const char *workflow_op,
                             const char *lang, RosieChatReply *reply_out) {
    if (!la || !workflow_op || !*workflow_op || !reply_out) return false;
    return rosie_wf_studio_handle_llm_op(&la->wf_builder, &k_lx_wf_studio_host, la,
                                         workflow_op, lang,
                                         reply_out->say, sizeof(reply_out->say));
}

static bool spawn_wf_picker_job(RosieLinuxAgent *la, bool is_web,
                                const char *prompt, const char *out_yaml_path) {
    if (!la || atomic_load(&la->shutting_down)) return false;
    WfPickJob *job = (WfPickJob *)calloc(1u, sizeof(WfPickJob));
    if (!job) return false;
    job->la = la;
    job->is_web = is_web;
    if (prompt && *prompt) rosie_strlcpy(job->prompt, prompt, sizeof(job->prompt));
    if (out_yaml_path && *out_yaml_path) rosie_strlcpy(job->out_path, out_yaml_path, sizeof(job->out_path));

    bool ok = agent_spawn_bg_thread(la, wf_picker_thread, job);
    if (!ok) free(job);
    return ok;
}

bool rosie_linux_agent_pick_web_anchor(RosieLinuxAgent *la, const char *prompt,
                                       const char *out_yaml_path) {
    return spawn_wf_picker_job(la, true, prompt, out_yaml_path);
}

bool rosie_linux_agent_pick_native_anchor(RosieLinuxAgent *la, const char *intent,
                                          const char *out_yaml_path) {
    return spawn_wf_picker_job(la, false, intent, out_yaml_path);
}
