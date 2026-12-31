/* Event-driven GTK4 + gtk4-layer-shell HUD for rosie.
 *
 * Performance design:
 *  - Uses Linux inotify (GFileMonitor) on $XDG_RUNTIME_DIR/voxtype/ instead of polling.
 *  - Uses a non-blocking GIOChannel on audio.sock inside the main GLib loop (zero threads).
 *  - Detaches the 60 FPS frame timer completely whenever the HUD is hidden (0.0% idle CPU).
 */
#include "hud.h"
#include "ui_overlay.h"

#include "asr/asr.h"
#include "caption.h"
#include "compositor/compositor.h"
#include "config.h"
#include "core/rosie_glow.h"
#include "core/rosie_intent.h"
#include "core/rosie_loopback.h"
#include "core/rosie_mascot.h"
#include "core/rosie_media.h"
#include "core/rosie_pqc.h"
#include "core/rosie_remote.h"
#include "core/rosie_server.h"
#include "core/rosie_synth.h"
#include "core/rosie_tts.h"
#ifdef ROSIE_HAS_MTMD
#include "core/rosie_gemma_ctx.h"
#endif
#include "deliver.h"
#include "core/rosie_tls.h"
#include "llm/llm.h"
#include "mascot_render.h"
#include "meeting.h"
#include "meeting_hud.h"
#include "agent_hud.h"
#include "chat_hud.h"
#include "cu/agent_linux.h"
#include "cu/cu_radar.h"
#include "physics.h"
#include "preview/preview.h"
#include "render.h"
#include "state.h"
#include "theme.h"
#include "wake/wake.h"

#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define NUM_BARS             26
/* Generous centered Wayland layer surfaces so the dark contrast scrim + 3-color ambient
 * glow fade cleanly to 0% alpha with zero edge clipping across all 7 screen positions.
 */
#define HORIZ_SURF_WIDTH     1440
#define HORIZ_SURF_HEIGHT    320
#define CENTER_SURF_WIDTH    1160
#define CENTER_SURF_HEIGHT   420
#define CAPTION_WIDTH_MULT   1.50
#define HUD_MAX_BG_THREADS   32u

typedef struct {
    GThread     *thread;
    atomic_bool  finished;
} HudBgThreadSlot;

typedef struct {
    /* Options & config */
    char      *config_path;
    char      *position_override;
    char      *palette_override;
    char      *colors_path;
    bool       preview_mode;

    GMutex     cfg_mu;    /* C-10: guards cfg hot-reload swap & cross-thread vox_config_clone() */
    VoxConfig  cfg;
    VoxTheme   theme;
    VoxPaths   paths;
    int64_t    config_mtime;
    int64_t    colors_mtime;
    int        max_duration_secs;

    /* GTK widgets */
    GtkCssProvider *css_provider;
    GtkWidget      *win;
    GtkWidget      *overlay;
    GtkWidget      *glow_area;
    GtkWidget      *wrapper;
    GtkWidget      *shell;
    GtkWidget      *timer_label;
    GtkWidget      *status_label;
    GtkWidget      *wave_overlay;
    GtkWidget      *wave_area;
    GtkWidget      *proc_label;
    GtkWidget      *lang_area;
    GtkWidget      *chip_label;
    GtkWidget      *warn_label;
    GtkWidget      *progress_area;

    /* Event sources (all cleaned up on exit; tick_id == 0 when idle -> 0% CPU!) */
    VoxCaption       *caption;
    VoxPreviewEngine *preview;
    VoxWakeEngine    *wake;
    bool              wake_running;
    void             *asr_daemon; /* non-NULL when ASR_BACKEND=builtin runs in-process */
    RosieServer      *net_server;
    GMutex            srv_audio_mu;
    RosieLoopbackStream *srv_audio_loopback;
    char              srv_bind_active[64];
    int               srv_port_active;
    char              srv_token_active[128];
    char              srv_pq_pin_active[128];
    guint             srv_status_timer_id;

    /* Milestone 16: Optional Thin-Client Remote VWP1 Offloading (0 MB local VRAM!) */
    GMutex             remote_mu; /* C-11: guards remote_cli pointer swap + ref/unref */
    RosieRemoteClient *remote_cli;
    char               rem_host_active[128];
    int                rem_port_active;
    char               rem_token_active[128];
    char               rem_pin_active[65];
    char               rem_pq_pin_active[128];

    /* H-02: Pending Tier-2 remote approval challenge tracking */
    GMutex             approval_mu;
    uint32_t           approval_req_seq;
    uint32_t           pending_approval_req_id;

    /* C-06: Captured voice turn PCM / RMS / echo-bleed for biometric chat verification */
    GMutex             voice_turn_mu;
    float             *last_voice_pcm;
    size_t             last_voice_n_pcm;
    float              last_voice_rms;
    bool               last_voice_echo_bleed;
    int64_t            last_voice_ts_us;

    /* C-06: Live M64–M67 output policy state + meeting/TTS playback state mirror */
    GMutex             policy_mu;
    float              policy_tts_gain;
    bool               policy_tts_text_only;
    bool               policy_silent_display;
    RosiePrivacyHalo   policy_halo;
    atomic_bool        agent_meeting_active;
    atomic_bool        agent_playback_active;
    guint              playback_poll_id;

    /* C-12: Tracked background thread registry + shutdown fence */
    GMutex             bg_mu;
    HudBgThreadSlot    bg_threads[HUD_MAX_BG_THREADS];
    atomic_bool        shutting_down;
    GFileMonitor     *dir_monitor;
    GFileMonitor     *cfg_monitor;
    GIOChannel   *audio_chan;
    guint         audio_watch_id;
    guint         audio_reconnect_id;
    guint         tick_id;
    gint64        last_frame_us;
    int           last_timer_sec;
    guint         preview_timer_id;
    int           preview_step;

    /* State machine */
    VoxAsrState    asr_state;
    VoxDisplayMode mode;
    bool           edit_mode;
    bool           translate_mode;
    bool           submit_mode;
    bool           streaming_llm;
    bool           auto_stop_active;
    bool           auto_stop_heard_speech;
    bool           auto_stop_fired;
    int64_t        auto_stop_last_speech_us;
    char          *active_lang;
    char          *prev_lang;
    int64_t        mode_started_us;
    int64_t        record_started_us;
    double         accumulated_secs;
    double         auto_hide_secs;
    int64_t        transcribe_start_mtime;
    int64_t        last_notice_mtime;
    int64_t        last_pause_buf_mtime;
    int64_t        last_warmup_us;

    /* Portable pure-C17 glow texture buffer (320x80 premultiplied BGRA -> GPU Vulkan bilinear upscale!). */
    uint8_t         *glow_rgba;

    /* Animation & audio springs */
    VoxSpring opacity_spring;
    VoxSpring enter_spring; /* 0..1 critically damped pill rise + edge-welded glow bloom */
    VoxSpring lang_spring;  /* 0..1 kinetic vertical slot-roller transition for EN <-> TR */
    double    target_opacity;
    double    anim_time;
    VoxSpring pill_w_spring;
    int       last_pill_req_w;
    int       last_edge_margin;

    double    raw_levels[NUM_BARS];
    VoxSpring bar_springs[NUM_BARS];
    double    current_db;
    VoxSpring vol_spring;
    uint8_t   sock_buf[64];
    size_t    sock_buf_len;

    /* Hidden developer-only pill-less Wild Rose Mascot HUD (`[debug] mascot_hud`) */
    RosieMascotEngine mascot;
    RosieMascotPose   mascot_pose;
    bool              mascot_cancel_flash;
    char             *mascot_warn_text;

    /* Milestone 12: Local Meeting & System-Audio Engine + Ambient Corner HUD */
    VoxMeetingEngine *meeting;
    VoxMeetingHud    *meeting_hud;
    guint             call_nudge_timer_id;
    bool              call_nudge_inflight;
    bool              call_nudge_shown_for_call;
    char              call_nudge_dismissed_app[64];

    /* Milestone 13 Dev Debug Overlay: Live Tile & 4-Tier Moving-Object Radar (`[debug] cu_radar`) */
    RosieCuRadar     *cu_radar;

    /* Milestone 13.5: Live Hybrid Linux Desktop Agent + Unified Rosie Dock HUD */
    RosieLinuxAgent  *agent;
    VoxAgentHud      *agent_hud;
    RosieChatHud     *chat_hud;
    _Atomic uint64_t  chat_turn_gen;
    bool              capture_veiled;

    /* Milestone 14: Local Neural Supertonic-3 TTS & Hands-Free Conversational Auto-Listen */
    RosieTts         *tts;
    RosieAgentState   last_tts_agent_state;
    char              last_tts_prompt[220];
    char              last_tts_notice[200];
} HudApp;

static void hud_play_sfx(const HudApp *h, RosieSfxKind kind) {
    if (!h || h->preview_mode || !h->cfg.audio_sound_effects) return;
    rosie_synth_play(kind, h->cfg.audio_sound_volume);
}

static bool hud_mascot_active(const HudApp *h) {
    return h && h->cfg.debug_mascot_hud != ROSIE_MASCOT_HUD_OFF;
}

static void hud_sync_shell_visibility(HudApp *h) {
    if (!h || !h->shell) return;
    bool hide_pill = hud_mascot_active(h) && h->mode != VOX_MODE_LANG_SWITCH;
    gtk_widget_set_visible(h->shell, !hide_pill);
}

/* Forward declarations */
static void hud_ensure_ticking(HudApp *h);
static void hud_stop_ticking(HudApp *h);
static void hud_schedule_audio_reconnect(HudApp *h);
static void hud_sync_wake_listener(HudApp *h);
static void hud_sync_network_server(HudApp *h);
static void hud_sync_remote_client(HudApp *h);
static gboolean on_call_nudge_timer(gpointer userdata);
static bool hud_meeting_brain_fn(const char *sys_prompt, const char *user_prompt,
                                 int max_tokens, char *out, size_t out_cap, void *userdata);
static bool hud_meeting_is_active_fn(void *userdata);
static bool hud_meeting_voice_action_cb(int intent_id, const char *arg,
                                        char *reply_out, size_t reply_cap, void *userdata);
static bool hud_meeting_snap_json_cb(char *json_out, size_t json_cap, void *userdata);
static bool hud_meeting_companion_op_cb(const char *op, const char *arg1, const char *arg2,
                                        char *reply_out, size_t reply_cap, void *userdata);
static void hud_on_call_nudge_dismissed(const char *app_name, void *userdata);
static void on_agent_ui_snap(const RosieAgentSnapshot *snap, void *userdata);
static void on_chat_ui_snap(const RosieChatSnapshot *snap, void *userdata);
static void on_tts_ask_done(bool completed, void *userdata);
static void hud_begin_handsfree_listen(HudApp *h);
static void hud_sync_agent_live_flags(HudApp *h);
static void hud_on_privacy_policy(const RosieTurnOutcome *outcome, void *userdata);
static void hud_spawn_chat_or_look_ex(HudApp *h, bool is_look_cursor, bool from_voice, const char *text);
static void hud_spawn_chat_or_look(HudApp *h, bool is_look_cursor, const char *text);

/* ---------- C-10 Config Snapshot & C-12 Tracked Background Thread Helpers ---------- */

static bool hud_clone_cfg(HudApp *h, VoxConfig *out) {
    if (!h || !out) return false;
    g_mutex_lock(&h->cfg_mu);
    vox_config_clone(out, &h->cfg);
    g_mutex_unlock(&h->cfg_mu);
    return true;
}

typedef struct {
    GThreadFunc      fn;
    gpointer         data;
    HudBgThreadSlot *slot;
} HudBgTrampoline;

static gpointer hud_bg_trampoline_main(gpointer p) {
    HudBgTrampoline *tr = (HudBgTrampoline *)p;
    GThreadFunc fn = tr->fn;
    gpointer data = tr->data;
    HudBgThreadSlot *slot = tr->slot;
    free(tr);
    gpointer ret = fn(data);
    atomic_store_explicit(&slot->finished, true, memory_order_release);
    return ret;
}

static void hud_reap_finished_threads(HudApp *h) {
    if (!h) return;
    for (;;) {
        GThread *done_th = NULL;
        g_mutex_lock(&h->bg_mu);
        for (size_t i = 0; i < HUD_MAX_BG_THREADS; i++) {
            if (h->bg_threads[i].thread &&
                atomic_load_explicit(&h->bg_threads[i].finished, memory_order_acquire)) {
                done_th = h->bg_threads[i].thread;
                h->bg_threads[i].thread = NULL;
                atomic_store_explicit(&h->bg_threads[i].finished, false, memory_order_relaxed);
                break;
            }
        }
        g_mutex_unlock(&h->bg_mu);
        if (!done_th) break;
        g_thread_join(done_th);
    }
}

static bool hud_spawn_tracked_thread(HudApp *h, const char *name, GThreadFunc fn, gpointer data) {
    if (!h || !fn || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return false;
    hud_reap_finished_threads(h);

    HudBgTrampoline *tr = (HudBgTrampoline *)calloc(1u, sizeof(*tr));
    if (!tr) return false;

    g_mutex_lock(&h->bg_mu);
    if (atomic_load_explicit(&h->shutting_down, memory_order_acquire)) {
        g_mutex_unlock(&h->bg_mu);
        free(tr);
        return false;
    }
    int idx = -1;
    for (int i = 0; i < (int)HUD_MAX_BG_THREADS; i++) {
        if (!h->bg_threads[i].thread) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        g_mutex_unlock(&h->bg_mu);
        free(tr);
        return false;
    }
    atomic_store_explicit(&h->bg_threads[idx].finished, false, memory_order_relaxed);
    tr->fn   = fn;
    tr->data = data;
    tr->slot = &h->bg_threads[idx];
    GThread *th = g_thread_try_new(name ? name : "rosie-hud-bg", hud_bg_trampoline_main, tr, NULL);
    if (!th) {
        g_mutex_unlock(&h->bg_mu);
        free(tr);
        return false;
    }
    h->bg_threads[idx].thread = th;
    g_mutex_unlock(&h->bg_mu);
    return true;
}

static void hud_join_all_tracked_threads(HudApp *h) {
    if (!h) return;
    atomic_store_explicit(&h->shutting_down, true, memory_order_release);
    for (;;) {
        GThread *th = NULL;
        g_mutex_lock(&h->bg_mu);
        for (size_t i = 0; i < HUD_MAX_BG_THREADS; i++) {
            if (h->bg_threads[i].thread) {
                th = h->bg_threads[i].thread;
                h->bg_threads[i].thread = NULL;
                atomic_store_explicit(&h->bg_threads[i].finished, false, memory_order_relaxed);
                break;
            }
        }
        g_mutex_unlock(&h->bg_mu);
        if (!th) break;
        g_thread_join(th);
    }
}

/* H-16: Async background cleanup helpers so hot-reload never stalls GTK main thread */
static gpointer hud_async_destroy_remote_thread(gpointer data) {
    RosieRemoteClient *cli = (RosieRemoteClient *)data;
    if (cli) rosie_remote_destroy(cli);
    return NULL;
}

static gpointer hud_async_stop_server_thread(gpointer data) {
    RosieServer *srv = (RosieServer *)data;
    if (srv) rosie_server_stop(srv);
    return NULL;
}

static gpointer hud_async_release_tts_vram_thread(gpointer data) {
    char *eng = (char *)data;
    if (eng) {
        VoxConfig tmp = {0};
        tmp.tts_enabled = true;
        tmp.tts_engine  = eng;
        rosie_tts_release_gpu_memory(&tmp);
        free(eng);
    }
    return NULL;
}

#ifdef ROSIE_HAS_MTMD
static gpointer hud_async_unload_gemma_thread(gpointer data) {
    (void)data;
    rosie_gemma_unload();
    return NULL;
}
#endif

static void hud_scrub_and_unlink_file(const char *path) {
    if (!path || !*path) return;
    int fd = open(path, O_WRONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= 262144) {
            uint8_t zeros[512];
            memset(zeros, 0, sizeof(zeros));
            off_t rem = st.st_size;
            while (rem > 0) {
                size_t chunk = (rem > (off_t)sizeof(zeros)) ? sizeof(zeros) : (size_t)rem;
                ssize_t w = write(fd, zeros, chunk);
                if (w <= 0) break;
                rem -= w;
            }
        }
        close(fd);
    }
    g_unlink(path);
}

/* ---------- Built-in TLS 1.3 WebSocket Server Host Integration ---------- */

static void hud_srv_get_config(RosieConfig *out_cfg, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!out_cfg) return;
    memset(out_cfg, 0, sizeof(*out_cfg));
    if (!h || !hud_clone_cfg(h, out_cfg)) {
        rosie_config_load(out_cfg, h ? h->config_path : NULL, NULL, NULL);
    }
}

static void hud_srv_get_hist_paths(char *ram_out, size_t rcap, char *disk_out, size_t dcap, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (ram_out && rcap > 0)   rosie_strlcpy(ram_out, (h && h->paths.history_file) ? h->paths.history_file : "", rcap);
    if (disk_out && dcap > 0)  rosie_strlcpy(disk_out, (h && h->paths.disk_history_file) ? h->paths.disk_history_file : "", dcap);
}

static void hud_srv_get_active_lang(char *lang_out, size_t cap, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !lang_out || cap == 0) return;
    VoxConfig cfg_snap;
    memset(&cfg_snap, 0, sizeof(cfg_snap));
    if (!hud_clone_cfg(h, &cfg_snap)) {
        rosie_strlcpy(lang_out, "en", cap);
        return;
    }
    g_autofree char *l = vox_active_language(&h->paths, &cfg_snap);
    rosie_strlcpy(lang_out, l ? l : "en", cap);
    vox_config_clear(&cfg_snap);
}

static void hud_srv_set_active_lang(const char *lang, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !lang || !*lang) return;
    vox_write_atomic(h->paths.active_lang, lang);
}

static void hud_srv_deliver_to_desktop(const char *text, bool auto_submit, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    bool restore = true;
    if (h) {
        g_mutex_lock(&h->cfg_mu);
        restore = h->cfg.asr_restore_clipboard;
        g_mutex_unlock(&h->cfg_mu);
    }
    if (text && *text) {
        vox_deliver_paste_wayland(text, restore, auto_submit);
    } else if (auto_submit) {
        vox_deliver_send_return();
    }
}

static bool hud_srv_llm_generate(
    const char    *sys_prompt,
    const char    *user_prompt,
    const uint8_t *image_opt,
    uint32_t       image_len,
    uint16_t       max_tokens,
    char          *out,
    size_t         out_cap,
    void          *userdata
) {
    (void)image_opt;
    (void)image_len;
    HudApp *h = (HudApp *)userdata;
    if (!h || !out || out_cap == 0) return false;
    out[0] = '\0';

    RosieConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    if (!hud_clone_cfg(h, &cfg)) return false;

    char *resp = NULL;
    int mt = max_tokens > 0 ? (int)max_tokens : 256;
#ifdef ROSIE_HAS_MTMD
    resp = rosie_gemma_generate_text(&cfg, sys_prompt ? sys_prompt : "",
                                     user_prompt ? user_prompt : "", 0.2f, mt, NULL, NULL);
#else
    (void)mt;
    const VoxLlmBackend *llm = vox_llm_backend();
    if (llm && llm->transform) {
        resp = llm->transform(&cfg, user_prompt ? user_prompt : "", sys_prompt ? sys_prompt : "",
                              "remote", NULL, NULL);
    }
#endif
    rosie_config_clear(&cfg);
    if (!resp || !*resp) {
        free(resp);
        return false;
    }
    rosie_strlcpy(out, resp, out_cap);
    free(resp);
    return true;
}

static bool hud_srv_tts_synthesize(
    const char *text,
    const char *lang,
    const char *voice,
    double      speed,
    int16_t   **pcm16_out,
    size_t     *n_samples_out,
    uint32_t   *sample_rate_out,
    void       *userdata
) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->tts || !text || !*text || !pcm16_out || !n_samples_out || !sample_rate_out) return false;

    VoxConfig cfg_snap;
    memset(&cfg_snap, 0, sizeof(cfg_snap));
    if (!hud_clone_cfg(h, &cfg_snap)) return false;

    float *f_pcm = NULL;
    size_t n_pcm = 0u;
    const char *eff_lang = (lang && *lang && strcmp(lang, "auto") != 0)
                         ? lang
                         : rosie_tts_detect_lang(text, cfg_snap.primary_language ? cfg_snap.primary_language : "en");
    const char *eff_voice = (voice && *voice) ? voice : (cfg_snap.tts_voice ? cfg_snap.tts_voice : "default");
    bool ok = rosie_tts_synthesize(h->tts, text, eff_lang, eff_voice,
                                   (float)(speed > 0.1 ? speed : cfg_snap.tts_speed),
                                   cfg_snap.tts_steps, 1.0f, &f_pcm, &n_pcm) &&
              f_pcm && n_pcm > 0u;
    vox_config_clear(&cfg_snap);
    if (!ok) {
        free(f_pcm);
        return false;
    }
    int16_t *pcm16 = (int16_t *)malloc(n_pcm * sizeof(int16_t));
    if (!pcm16) {
        free(f_pcm);
        return false;
    }
    for (size_t i = 0; i < n_pcm; i++) {
        float v = f_pcm[i];
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        pcm16[i] = (int16_t)(v * 32767.0f);
    }
    free(f_pcm);
    *pcm16_out       = pcm16;
    *n_samples_out   = n_pcm;
    *sample_rate_out = ROSIE_TTS_SAMPLE_RATE;
    return true;
}

static bool hud_str_has_ctrl(const char *s) {
    if (!s) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '\r' || *p == '\n' || (*p < 0x20u && *p != '\t') || *p == 0x7Fu) return true;
    }
    return false;
}

static bool hud_is_allowed_remote_agent_cmd(const char *cmd) {
    if (!cmd || !*cmd) return false;
    static const char *const kAllowed[] = {
        "run", "chat", "steer", "reply", "pause", "resume",
        "stop", "cancel", "next", "look-cursor", "look-screen",
        "chat-start", "chat-end", "chat-input", "approve", "deny",
        "incognito-toggle", "incognito-on", "incognito-off",
        "panic-lock", "workflows-list"
    };
    for (size_t i = 0; i < G_N_ELEMENTS(kAllowed); i++) {
        if (g_ascii_strcasecmp(cmd, kAllowed[i]) == 0) return true;
    }
    return false;
}

static bool hud_srv_agent_cmd(const char *cmd, const char *arg, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->paths.agent_cmd || !cmd || !*cmd) return false;
    if (atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return false;

    /* H-02 defense-in-depth: validate command allowlist, reject control/newline injection,
     * verify pending approval req_id on "approve", and block "next" during Tier-2 confirm. */
    if (!hud_is_allowed_remote_agent_cmd(cmd) || hud_str_has_ctrl(cmd) || hud_str_has_ctrl(arg)) {
        return false;
    }
    if (g_ascii_strcasecmp(cmd, "next") == 0) {
        if (h->agent && rosie_linux_agent_get_state(h->agent) == ROSIE_AGENT_CONFIRMING) {
            return false;
        }
    }
    if (g_ascii_strcasecmp(cmd, "approve") == 0) {
        if (!arg || !*arg) return false;
        char *endp = NULL;
        unsigned long rid = strtoul(arg, &endp, 10);
        if (!endp || *endp != '\0' || rid == 0ul || rid > UINT32_MAX) return false;
        g_mutex_lock(&h->approval_mu);
        bool valid = (h->pending_approval_req_id != 0u && h->pending_approval_req_id == (uint32_t)rid);
        if (valid) h->pending_approval_req_id = 0u;
        g_mutex_unlock(&h->approval_mu);
        if (!valid) return false;
        return vox_write_atomic(h->paths.agent_cmd, "approve");
    }
    if (g_ascii_strcasecmp(cmd, "deny") == 0) {
        g_mutex_lock(&h->approval_mu);
        h->pending_approval_req_id = 0u;
        g_mutex_unlock(&h->approval_mu);
        return vox_write_atomic(h->paths.agent_cmd, "deny");
    }

    g_autofree char *payload = (arg && *arg)
        ? g_strdup_printf("%s %s", cmd, arg)
        : g_strdup(cmd);
    return vox_write_atomic(h->paths.agent_cmd, payload);
}

static void hud_broadcast_last_speaker_ctx(HudApp *h) {
    if (!h || !h->agent || !h->net_server) return;
    RosieTurnOutcome tout;
    if (!rosie_linux_agent_get_last_turn_outcome(h->agent, &tout)) return;
    VwpSpeakerCtxMsg sctx;
    memset(&sctx, 0, sizeof(sctx));
    const char *sname = tout.turn_speaker[0] ? tout.turn_speaker : tout.authz.identity_id;
    if (sname && strcmp(sname, "sandbox") != 0) {
        rosie_strlcpy(sctx.speaker_name, sname, sizeof(sctx.speaker_name));
    }
    sctx.role          = (uint8_t)tout.effective_role;
    sctx.halo          = (uint8_t)tout.halo;
    sctx.is_co_speaker = tout.is_co_speaker;
    rosie_strlcpy(sctx.lang, tout.preferred_lang[0] ? tout.preferred_lang : "en", sizeof(sctx.lang));
    rosie_server_broadcast_speaker_ctx(h->net_server, &sctx);
}

static void hud_srv_remote_voice_audio(
    const float *pcm_16k,
    size_t       n_samples,
    bool         is_owner_conn,
    bool         device_trusted_owner,
    bool         is_chat_session,
    const char  *device_name,
    void        *userdata
) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->agent || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    VwpSpeakerCtxMsg sctx;
    if (rosie_linux_agent_identify_remote_pcm(h->agent, pcm_16k, n_samples,
                                              is_owner_conn, device_trusted_owner,
                                              is_chat_session, device_name, &sctx)) {
        if (h->net_server) rosie_server_broadcast_speaker_ctx(h->net_server, &sctx);
    }
}

static size_t hud_srv_enroll_speaker_pcm(
    const char  *profile_name,
    const float *pcm_16k,
    size_t       n_samples,
    char        *detail_out,
    size_t       detail_cap,
    void        *userdata
) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->agent || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) {
        if (detail_out && detail_cap > 0u) rosie_strlcpy(detail_out, "ERR:Host agent unavailable", detail_cap);
        return 0u;
    }
    VwpSpeakerCtxMsg sctx;
    size_t n = rosie_linux_agent_enroll_speaker_pcm(h->agent, profile_name, pcm_16k, n_samples,
                                                    detail_out, detail_cap, &sctx);
    if (n > 0u && h->net_server && sctx.speaker_name[0]) {
        rosie_server_broadcast_speaker_ctx(h->net_server, &sctx);
    }
    return n;
}

static bool hud_srv_chat_op(
    VwpChatOp       op,
    const char     *lang,
    const char     *text,
    RosieChatReply *reply_out,
    void           *userdata
) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->agent) return false;
    /* Headless client-scoped chat: phone/satellite chats NEVER pop up the desktop Chat HUD
     * or play TTS on the desktop speakers! */
    if (op == VWP_CHAT_OP_START) {
        rosie_linux_agent_remote_chat_start(h->agent, lang);
        return true;
    }
    if (op == VWP_CHAT_OP_END) {
        rosie_linux_agent_remote_chat_end(h->agent);
        return true;
    }
    if (op == VWP_CHAT_OP_SYNC) {
        RosieChatSnapshot cs;
        rosie_linux_agent_remote_chat_get_snapshot(h->agent, &cs);
        if (h->net_server) {
            VwpChatSnapMsg vs;
            memset(&vs, 0, sizeof(vs));
            vs.active       = cs.active;
            vs.phase        = (uint8_t)cs.phase;
            vs.task_running = cs.task_running;
            vs.seq          = cs.seq;
            vs.turn_count   = (uint16_t)cs.turn_count;
            rosie_strlcpy(vs.last_user, cs.last_user, sizeof(vs.last_user));
            rosie_strlcpy(vs.last_rosie, cs.last_rosie, sizeof(vs.last_rosie));
            rosie_strlcpy(vs.active_task, cs.active_task, sizeof(vs.active_task));
            rosie_server_broadcast_chat_snap(h->net_server, &vs);
        }
        return true;
    }
    if (op == VWP_CHAT_OP_TURN && text && *text && reply_out) {
        bool ok = rosie_linux_agent_chat_turn_remote(h->agent, text, lang, reply_out);
        hud_broadcast_last_speaker_ctx(h);
        return ok;
    }
    return false;
}

static bool hud_srv_chat_op_stream(
    VwpChatOp       op,
    const char     *lang,
    const char     *text,
    RosieChatReply *reply_out,
    void          (*on_delta)(const char *partial_text, void *delta_ud),
    void           *delta_ud,
    void           *userdata
) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->agent) return false;
    if (op == VWP_CHAT_OP_TURN && text && *text && reply_out) {
        bool ok = rosie_linux_agent_chat_turn_remote_stream(h->agent, text, lang, on_delta, delta_ud, reply_out);
        hud_broadcast_last_speaker_ctx(h);
        return ok;
    }
    return hud_srv_chat_op(op, lang, text, reply_out, userdata);
}

static bool hud_srv_vault_query(
    const char *query,
    char       *results_out,
    size_t      results_cap,
    void       *userdata
) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->agent || !results_out || results_cap < 4u) return false;
    if (atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return false;

    const char *q = query ? query : "";
    while (*q == ' ' || *q == '\t') q++;

    /* Owner-authenticated companion agent control (`@op:agent|<cmd>|<arg>`) — strictly blocks "approve"
     * so Tier-2 confirmation codes can NEVER be bypassed via companion RPC. */
    if (strncmp(q, "@op:agent|", 10u) == 0) {
        const char *rest = q + 10;
        const char *bar = strchr(rest, '|');
        char cmd[48] = "";
        char arg[512] = "";
        if (bar) {
            size_t clen = (size_t)(bar - rest);
            if (clen >= sizeof(cmd)) clen = sizeof(cmd) - 1u;
            memcpy(cmd, rest, clen);
            cmd[clen] = '\0';
            rosie_strlcpy(arg, bar + 1, sizeof(arg));
        } else {
            rosie_strlcpy(cmd, rest, sizeof(cmd));
        }
        if (g_ascii_strcasecmp(cmd, "approve") == 0) {
            rosie_strlcpy(results_out, "{\"ok\":false,\"error\":\"Tier-2 approval requires confirmation code\"}", results_cap);
            return false;
        }
        bool ok = hud_srv_agent_cmd(cmd, arg, h);
        rosie_linux_agent_companion_rpc(h->agent, "@sync:all", results_out, results_cap);
        return ok;
    }

    /* Owner-authenticated desktop settings updates (`@op:settings|<key>|<val>`) */
    if (strncmp(q, "@op:settings|", 13u) == 0) {
        const char *rest = q + 13;
        const char *bar = strchr(rest, '|');
        char key[64] = "";
        char val[128] = "";
        if (bar) {
            size_t klen = (size_t)(bar - rest);
            if (klen >= sizeof(key)) klen = sizeof(key) - 1u;
            memcpy(key, rest, klen);
            key[klen] = '\0';
            rosie_strlcpy(val, bar + 1, sizeof(val));
        } else {
            rosie_strlcpy(key, rest, sizeof(key));
        }
        bool ok = false;
        g_autofree char *cfg_path = rosie_config_default_path();
        if (strcmp(key, "incognito") == 0) {
            bool on = (strcmp(val, "1") == 0 || g_ascii_strcasecmp(val, "true") == 0);
            rosie_linux_agent_set_incognito(h->agent, on);
            if (cfg_path) rosie_config_write_key(cfg_path, "privacy", "incognito", on ? "true" : "false");
            ok = true;
        } else if (strcmp(key, "panic_lock") == 0) {
            rosie_linux_agent_panic_lock(h->agent);
            ok = true;
        } else if (strcmp(key, "lang") == 0 && val[0] && !hud_str_has_ctrl(val)) {
            hud_srv_set_active_lang(val, h);
            if (cfg_path) rosie_config_write_string(cfg_path, "languages", "primary", val);
            ok = true;
        } else if (strcmp(key, "tts_voice") == 0 && val[0] && !hud_str_has_ctrl(val)) {
            if (cfg_path) ok = rosie_config_write_string(cfg_path, "tts", "voice", val);
        } else if (strcmp(key, "tts_speed") == 0 && val[0]) {
            double sp = g_ascii_strtod(val, NULL);
            if (sp >= 0.5 && sp <= 2.0 && cfg_path) {
                char num[32];
                g_ascii_formatd(num, sizeof(num), "%.2f", sp);
                ok = rosie_config_write_key(cfg_path, "tts", "speed", num);
            }
        } else if (strcmp(key, "palette") == 0 && val[0] && !hud_str_has_ctrl(val)) {
            if (cfg_path) ok = rosie_config_write_string(cfg_path, "ui", "palette", val);
        } else if (strcmp(key, "wake_enabled") == 0) {
            bool on = (strcmp(val, "1") == 0 || g_ascii_strcasecmp(val, "true") == 0);
            if (cfg_path) ok = rosie_config_write_key(cfg_path, "wake", "enabled", on ? "true" : "false");
        } else if (strcmp(key, "meeting_indicator") == 0) {
            bool on = (strcmp(val, "1") == 0 || g_ascii_strcasecmp(val, "true") == 0);
            if (cfg_path) ok = rosie_config_write_key(cfg_path, "meeting", "live_indicator", on ? "true" : "false");
        } else if (strcmp(key, "open_settings") == 0) {
            const char *argv_set[] = { "/proc/self/exe", "settings", NULL };
            GError *serr = NULL;
            ok = g_spawn_async(NULL, (char **)argv_set, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, &serr);
            if (serr) g_error_free(serr);
        }
        rosie_linux_agent_companion_rpc(h->agent, "@sync:all", results_out, results_cap);
        return ok;
    }

    return rosie_linux_agent_companion_rpc(h->agent, q, results_out, results_cap);
}

static bool hud_srv_vault_blob(
    const VwpVaultBlobReqMsg *req,
    VwpVaultBlobRespMsg      *resp_out,
    void                     *userdata
) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->agent || !req || !resp_out) return false;
    if (atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return false;
    return rosie_linux_agent_vault_blob(h->agent, req, resp_out);
}

static bool hud_srv_clipboard_set(const char *utf8_text, void *userdata) {
    (void)userdata;
    if (!utf8_text) return false;
    const char *wl_argv[]  = { "wl-copy", "--", utf8_text, NULL };
    const char *x11_argv[] = { "xclip", "-selection", "clipboard", NULL };
    if (!vox_compositor_is_x11()) {
        GError *err = NULL;
        gint st = 0;
        gboolean ok = g_spawn_sync(NULL, (char **)wl_argv, NULL,
                                   G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                   NULL, NULL, NULL, NULL, &st, &err);
        if (err) g_error_free(err);
        return ok == TRUE && st == 0;
    }
    int in_fd = -1;
    GError *err = NULL;
    GPid pid = 0;
    if (!g_spawn_async_with_pipes(NULL, (char **)x11_argv, NULL,
                                  G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                  NULL, NULL, &pid, &in_fd, NULL, NULL, &err)) {
        if (err) g_error_free(err);
        return false;
    }
    if (in_fd >= 0) {
        size_t len = strlen(utf8_text);
        if (len > 0u) (void)write(in_fd, utf8_text, len);
        close(in_fd);
    }
    g_spawn_close_pid(pid);
    return true;
}

static bool hud_srv_clipboard_get(char *out_buf, size_t out_cap, void *userdata) {
    (void)userdata;
    if (!out_buf || out_cap == 0u) return false;
    out_buf[0] = '\0';
    const char *wl_argv[]  = { "wl-paste", "--no-newline", NULL };
    const char *x11_argv[] = { "xclip", "-o", "-selection", "clipboard", NULL };
    const char **argv = vox_compositor_is_x11() ? x11_argv : wl_argv;
    gchar *std_out = NULL;
    gint st = 0;
    GError *err = NULL;
    gboolean ok = g_spawn_sync(NULL, (char **)argv, NULL,
                               G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                               NULL, NULL, &std_out, NULL, &st, &err);
    if (err) g_error_free(err);
    if (ok == TRUE && st == 0 && std_out) {
        rosie_strlcpy(out_buf, std_out, out_cap);
        g_free(std_out);
        return true;
    }
    g_free(std_out);
    return false;
}

static void on_srv_loopback_pcm(const float *samples, size_t n_samples, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    RosieServer *srv = h->net_server;
    if (srv) rosie_server_push_desktop_audio(srv, samples, n_samples, ROSIE_LOOPBACK_SAMPLE_RATE);
}

#ifdef ROSIE_HAS_OPUS
static void on_srv_loopback_hifi(const float *interleaved_pcm, size_t n_frames,
                                 int sample_rate, int channels, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    RosieServer *srv = h->net_server;
    if (srv) rosie_server_push_desktop_audio_ex(srv, interleaved_pcm, n_frames, sample_rate, channels);
}
#endif

static void hud_srv_desktop_audio_toggle(bool enable, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h) return;
    const RosieLoopbackBackend *lb = rosie_loopback_backend();
    if (!lb) return;
    g_mutex_lock(&h->srv_audio_mu);
    if (enable && !h->srv_audio_loopback &&
        !atomic_load_explicit(&h->shutting_down, memory_order_acquire)) {
#ifdef ROSIE_HAS_OPUS
        if (lb->start_hifi) {
            h->srv_audio_loopback = lb->start_hifi(on_srv_loopback_hifi, h);
        }
#endif
        if (!h->srv_audio_loopback && lb->start) {
            h->srv_audio_loopback = lb->start(on_srv_loopback_pcm, h);
        }
    } else if (!enable && h->srv_audio_loopback && lb->stop) {
        RosieLoopbackStream *old = h->srv_audio_loopback;
        h->srv_audio_loopback = NULL;
        g_mutex_unlock(&h->srv_audio_mu);
        lb->stop(old);
        return;
    }
    g_mutex_unlock(&h->srv_audio_mu);
}

static void hud_srv_target_output_changed(const char *output_name, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->agent) return;
    if (atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    rosie_linux_agent_set_target_output(h->agent, output_name);
}

static bool hud_srv_remote_input(
    const VwpRemoteInputMsg *in,
    int32_t                  src_x,
    int32_t                  src_y,
    int32_t                  src_w,
    int32_t                  src_h,
    void                    *userdata
) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->agent || !in) return false;
    if (atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return false;
    return rosie_linux_agent_remote_input(h->agent, in, src_x, src_y, src_w, src_h);
}

typedef struct {
    HudApp           *h;
    RosieChatSnapshot snap;
} RemoteChatSnapDispatch;

static gboolean on_rem_chat_snap_main(gpointer data) {
    RemoteChatSnapDispatch *d = (RemoteChatSnapDispatch *)data;
    if (d && d->h && !atomic_load_explicit(&d->h->shutting_down, memory_order_acquire) &&
        d->h->chat_hud) {
        rosie_chat_hud_on_snapshot(d->h->chat_hud, &d->snap);
    }
    g_free(d);
    return G_SOURCE_REMOVE;
}

static void hud_rem_on_chat_snap(const VwpChatSnapMsg *vs, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !vs || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    RemoteChatSnapDispatch *d = g_new0(RemoteChatSnapDispatch, 1);
    d->h = h;
    d->snap.active       = vs->active;
    d->snap.phase        = (RosieChatPhase)vs->phase;
    d->snap.task_running = vs->task_running;
    d->snap.seq          = vs->seq;
    d->snap.turn_count   = vs->turn_count;
    rosie_strlcpy(d->snap.last_user, vs->last_user, sizeof(d->snap.last_user));
    rosie_strlcpy(d->snap.last_rosie, vs->last_rosie, sizeof(d->snap.last_rosie));
    rosie_strlcpy(d->snap.active_task, vs->active_task, sizeof(d->snap.active_task));
    g_idle_add_full(G_PRIORITY_DEFAULT, on_rem_chat_snap_main, d, NULL);
}

static void *hud_remote_ref_void(void *p) {
    return (void *)rosie_remote_ref((RosieRemoteClient *)p);
}

static void hud_remote_unref_void(void *p) {
    rosie_remote_unref((RosieRemoteClient *)p);
}

static bool hud_remote_tts_fn(
    const char *text,
    const char *lang,
    const char *voice,
    float       speed,
    float       volume,
    float     **pcm_out,
    size_t     *n_out,
    void       *userdata
) {
    /* C-11: userdata is a refcounted RosieRemoteClient* held alive by rosie_tts_set_remote_fn_ex(). */
    RosieRemoteClient *cli = (RosieRemoteClient *)userdata;
    if (!cli) return false;
    return rosie_remote_tts_request(cli, text, lang, voice,
                                    (double)speed, (double)volume, pcm_out, n_out, 25000);
}

static void hud_destroy_remote_off_main(HudApp *h, RosieRemoteClient *old_cli) {
    if (!old_cli) return;
    if (!hud_spawn_tracked_thread(h, "rosie-rem-stop", hud_async_destroy_remote_thread, old_cli)) {
        rosie_remote_destroy(old_cli);
    }
}

static const char *hud_resolve_pq_pin(const HudApp *h) {
    if (h && h->cfg.server_pq_pin && h->cfg.server_pq_pin[0]) {
        return h->cfg.server_pq_pin;
    }
    const char *env_pq_pin = rosie_env("ROSIE_PQ_PIN");
    return (env_pq_pin && *env_pq_pin) ? env_pq_pin : NULL;
}

static void hud_sync_remote_client(HudApp *h) {
    if (!h || h->preview_mode) return;
    bool want = h->cfg.remote_enabled &&
                h->cfg.remote_host && h->cfg.remote_host[0] &&
                h->cfg.remote_token && h->cfg.remote_token[0];
    if (!want) {
        if (h->agent) rosie_linux_agent_set_remote(h->agent, NULL);
        if (h->tts)   rosie_tts_set_remote_fn_ex(h->tts, NULL, NULL, NULL, NULL);
        g_mutex_lock(&h->remote_mu);
        RosieRemoteClient *old_cli = h->remote_cli;
        h->remote_cli = NULL;
        g_mutex_unlock(&h->remote_mu);
        hud_destroy_remote_off_main(h, old_cli);
        h->rem_host_active[0]  = '\0';
        h->rem_port_active     = 0;
        rosie_secure_zero(h->rem_token_active, sizeof(h->rem_token_active));
        h->rem_pin_active[0]   = '\0';
        rosie_secure_zero(h->rem_pq_pin_active, sizeof(h->rem_pq_pin_active));
        return;
    }

    int port = h->cfg.remote_port > 0 ? h->cfg.remote_port : 7878;
    const char *pin = (h->cfg.remote_cert_pin && h->cfg.remote_cert_pin[0]) ? h->cfg.remote_cert_pin : "";
    const char *pq_pin = hud_resolve_pq_pin(h);
    const char *pq_s = pq_pin ? pq_pin : "";
    g_mutex_lock(&h->remote_mu);
    RosieRemoteClient *cur_cli = rosie_remote_ref(h->remote_cli);
    g_mutex_unlock(&h->remote_mu);
    bool same = (cur_cli != NULL &&
                 port == h->rem_port_active &&
                 strcmp(h->cfg.remote_host, h->rem_host_active) == 0 &&
                 strcmp(h->cfg.remote_token, h->rem_token_active) == 0 &&
                 strcmp(pin, h->rem_pin_active) == 0 &&
                 strcmp(pq_s, h->rem_pq_pin_active) == 0);
    if (same) {
        if (h->agent) rosie_linux_agent_set_remote(h->agent, cur_cli);
        if (h->tts) {
            rosie_tts_set_remote_fn_ex(h->tts, hud_remote_tts_fn, cur_cli,
                                       hud_remote_ref_void, hud_remote_unref_void);
        }
        rosie_remote_unref(cur_cli);
        return;
    }
    rosie_remote_unref(cur_cli);

    if (h->agent) rosie_linux_agent_set_remote(h->agent, NULL);
    if (h->tts)   rosie_tts_set_remote_fn_ex(h->tts, NULL, NULL, NULL, NULL);
    g_mutex_lock(&h->remote_mu);
    RosieRemoteClient *old_cli = h->remote_cli;
    h->remote_cli = NULL;
    g_mutex_unlock(&h->remote_mu);
    hud_destroy_remote_off_main(h, old_cli);

    RosieRemoteParams rp;
    memset(&rp, 0, sizeof(rp));
    rosie_strlcpy(rp.host, h->cfg.remote_host, sizeof(rp.host));
    rp.port = port;
    rosie_strlcpy(rp.token, h->cfg.remote_token, sizeof(rp.token));
    rosie_strlcpy(rp.cert_pin, pin, sizeof(rp.cert_pin));
    if (pq_pin && *pq_pin) {
        rosie_strlcpy(rp.pq_pin, pq_pin, sizeof(rp.pq_pin));
    }
    rosie_strlcpy(rp.device_name, "rosie-linux", sizeof(rp.device_name));
    rp.codec_pref = h->cfg.remote_codec;

    RosieRemoteCallbacks rcb;
    memset(&rcb, 0, sizeof(rcb));
    rcb.on_chat_snap = hud_rem_on_chat_snap;
    rcb.userdata     = h;
    RosieRemoteClient *new_cli = rosie_remote_create(&rp, &rcb);
    rosie_secure_zero(rp.token, sizeof(rp.token));
    rosie_secure_zero(rp.pq_pin, sizeof(rp.pq_pin));
    if (new_cli) {
        g_mutex_lock(&h->remote_mu);
        h->remote_cli = new_cli;
        g_mutex_unlock(&h->remote_mu);
        rosie_strlcpy(h->rem_host_active, rp.host, sizeof(h->rem_host_active));
        h->rem_port_active = rp.port;
        rosie_strlcpy(h->rem_token_active, h->cfg.remote_token, sizeof(h->rem_token_active));
        rosie_strlcpy(h->rem_pin_active, rp.cert_pin, sizeof(h->rem_pin_active));
        rosie_strlcpy(h->rem_pq_pin_active, pq_s, sizeof(h->rem_pq_pin_active));
        if (h->agent) rosie_linux_agent_set_remote(h->agent, new_cli);
        if (h->tts) {
            rosie_tts_set_remote_fn_ex(h->tts, hud_remote_tts_fn, new_cli,
                                       hud_remote_ref_void, hud_remote_unref_void);
        }
        fprintf(stderr, "rosie: remote thin-client offloading enabled -> wss://%s:%d\n", rp.host, rp.port);
        fflush(stderr);
    }
}

static void hud_write_server_status_file(HudApp *h) {
    if (!h || !h->paths.dir) return;
    g_autofree char *st_path = g_build_filename(h->paths.dir, "server_status", NULL);
    if (!h->net_server) {
        g_unlink(st_path);
        return;
    }
    RosieServerStatus st;
    rosie_server_get_status(h->net_server, &st);
    g_autofree char *body = g_strdup_printf(
        "running=%d\nip=%s\nport=%d\nclients=%d\nactive=%d\nreqs=%llu\nfp=%s\n",
        st.running ? 1 : 0, st.local_ip, st.port,
        st.connected_clients, st.active_sessions,
        (unsigned long long)st.total_requests, st.cert_fingerprint
    );
    vox_write_atomic(st_path, body);
}

static gboolean on_srv_status_tick(gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->net_server) {
        if (h) h->srv_status_timer_id = 0;
        return G_SOURCE_REMOVE;
    }
    hud_write_server_status_file(h);
    return G_SOURCE_CONTINUE;
}

static void hud_sync_network_server(HudApp *h) {
    if (!h || h->preview_mode) return;
    if (!h->cfg.server_enabled) {
        if (h->srv_status_timer_id) {
            g_source_remove(h->srv_status_timer_id);
            h->srv_status_timer_id = 0;
        }
        if (h->net_server) {
            RosieServer *old_srv = h->net_server;
            h->net_server = NULL;
            if (!hud_spawn_tracked_thread(h, "rosie-srv-stop", hud_async_stop_server_thread, old_srv)) {
                rosie_server_stop(old_srv);
            }
            fprintf(stderr, "rosie: network server stopped\n");
            fflush(stderr);
        }
        rosie_secure_zero(h->srv_token_active, sizeof(h->srv_token_active));
        rosie_secure_zero(h->srv_pq_pin_active, sizeof(h->srv_pq_pin_active));
        hud_write_server_status_file(h);
        return;
    }

    const char *bind_addr = (h->cfg.server_bind && *h->cfg.server_bind) ? h->cfg.server_bind : "0.0.0.0";
    int port = h->cfg.server_port > 0 ? h->cfg.server_port : 7878;
    const char *tok = (h->cfg.server_token && *h->cfg.server_token) ? h->cfg.server_token : "";
    const char *pq_pin = hud_resolve_pq_pin(h);
    const char *pq_s = pq_pin ? pq_pin : "";

    /* Auto-generate & persist 256-bit auth token on first enable! */
    char gen_tok[65] = "";
    if (!*tok && rosie_tls_generate_token(gen_tok)) {
        tok = gen_tok;
        if (h->config_path) {
            char qbuf[80];
            snprintf(qbuf, sizeof(qbuf), "\"%s\"", gen_tok);
            rosie_config_write_key(h->config_path, "server", "token", qbuf);
            g_mutex_lock(&h->cfg_mu);
            free(h->cfg.server_token);
            h->cfg.server_token = rosie_strdup(gen_tok);
            g_mutex_unlock(&h->cfg_mu);
        }
    }

    if (h->net_server) {
        bool need_restart = (port != h->srv_port_active ||
                             strcmp(bind_addr, h->srv_bind_active) != 0);
        if (!need_restart) {
            if (strcmp(tok, h->srv_token_active) != 0) {
                rosie_server_set_token(h->net_server, tok);
                rosie_strlcpy(h->srv_token_active, tok, sizeof(h->srv_token_active));
            }
            if (strcmp(pq_s, h->srv_pq_pin_active) != 0) {
                rosie_server_set_pq_pin(h->net_server, pq_pin);
                rosie_strlcpy(h->srv_pq_pin_active, pq_s, sizeof(h->srv_pq_pin_active));
            }
            hud_write_server_status_file(h);
            return;
        }
        rosie_server_stop(h->net_server);
        h->net_server = NULL;
    }

    RosieServerHooks hooks = {
        .get_config         = hud_srv_get_config,
        .get_history_paths  = hud_srv_get_hist_paths,
        .get_active_lang    = hud_srv_get_active_lang,
        .set_active_lang    = hud_srv_set_active_lang,
        .deliver_to_desktop = hud_srv_deliver_to_desktop,
        .on_remote_voice_audio = hud_srv_remote_voice_audio,
        .enroll_speaker_pcm    = hud_srv_enroll_speaker_pcm,
        .llm_generate       = hud_srv_llm_generate,
        .tts_synthesize     = hud_srv_tts_synthesize,
        .agent_cmd          = hud_srv_agent_cmd,
        .chat_op            = hud_srv_chat_op,
        .chat_op_stream     = hud_srv_chat_op_stream,
        .vault_query        = hud_srv_vault_query,
        .vault_blob         = hud_srv_vault_blob,
        .screen_capture           = h->agent ? rosie_linux_agent_screen_capture_backend(h->agent) : NULL,
        .virtual_display          = h->agent ? rosie_linux_agent_virtual_display_backend(h->agent) : NULL,
        .virtual_mic              = rosie_virtual_mic_backend(),
        .game_input               = h->agent ? rosie_linux_agent_game_input_backend(h->agent) : NULL,
        .on_target_output_changed = hud_srv_target_output_changed,
        .remote_input             = hud_srv_remote_input,
        .clipboard_set        = hud_srv_clipboard_set,
        .clipboard_get        = hud_srv_clipboard_get,
        .desktop_audio_toggle = hud_srv_desktop_audio_toggle,
        .pq_pairing_pin       = pq_pin,
        .userdata             = h,
    };
    h->net_server = rosie_server_start(bind_addr, port, tok, &hooks);
    if (h->net_server) {
        rosie_strlcpy(h->srv_bind_active, bind_addr, sizeof(h->srv_bind_active));
        h->srv_port_active = port;
        rosie_strlcpy(h->srv_token_active, tok, sizeof(h->srv_token_active));
        rosie_strlcpy(h->srv_pq_pin_active, pq_s, sizeof(h->srv_pq_pin_active));
        RosieServerStatus st;
        rosie_server_get_status(h->net_server, &st);
        fprintf(stderr, "rosie: TLS 1.3 binary WebSocket server listening on wss://%s:%d (fp=%.12s...)\n",
                st.local_ip, st.port, st.cert_fingerprint);
        fflush(stderr);
        hud_write_server_status_file(h);
        if (!h->srv_status_timer_id) {
            h->srv_status_timer_id = g_timeout_add_seconds(2, on_srv_status_tick, h);
        }
    } else {
        fprintf(stderr, "rosie: failed to start network server on %s:%d\n", bind_addr, port);
        fflush(stderr);
    }
}

static void hud_begin_handsfree_listen_ex(HudApp *h, bool barge_in) {
    if (!h || h->preview_mode) return;
    if (barge_in) {
        if (h->tts && rosie_tts_is_speaking(h->tts)) {
            rosie_tts_stop(h->tts);
            rosie_sleep_ms(60); /* brief PipeWire buffer drain before opening mic */
        }
    } else {
        /* Never auto-open the hands-free mic while Rosie's own TTS speaker output is active (prevents echo self-replies!) */
        if (h->tts && rosie_tts_is_speaking(h->tts)) return;
    }
    /* Never let a forgotten idle chat (>90s silent, no active task) hijack a fresh wake dictation! */
    if (h->agent) {
        (void)rosie_linux_agent_expire_stale_chat(h->agent, 90u);
    }
    /* Pre-warm TTS worker asynchronously while the user speaks so first reply has 0 cold start! */
    if (h->tts) rosie_tts_prewarm_async(h->tts, &h->cfg);
    const VoxAsrBackend *asr = vox_asr_backend();
    if (asr->get_state(&h->paths) == VOX_ASR_IDLE && !vox_is_paused(&h->paths)) {
        /* Pause wake listener cleanly before handing the mic to Voxtype + live preview. */
        if (h->wake && h->wake_running) {
            vox_wake_backend()->stop(h->wake);
            h->wake_running = false;
        }
        /* Pause any playing media (YouTube/Spotify) BEFORE opening the mic! */
        if (h->cfg.audio_auto_pause_media) {
            rosie_media_pause_if_playing();
        }
        g_unlink(h->paths.paused_flag);
        g_unlink(h->paths.tap_timestamp);
        g_unlink(h->paths.edit_selection);
        g_unlink(h->paths.translate_mode);
        g_unlink(h->paths.auto_submit);
        vox_write_atomic(h->paths.wake_session, "1");
        hud_play_sfx(h, ROSIE_SFX_WAKE);
        asr->start_recording();
    }
}

static void hud_begin_handsfree_listen(HudApp *h) {
    hud_begin_handsfree_listen_ex(h, false);
}

typedef struct {
    HudApp *h;
    bool    barge_in;
} WakeTriggerMsg;

static gboolean on_wake_trigger_main(gpointer userdata) {
    WakeTriggerMsg *msg = (WakeTriggerMsg *)userdata;
    HudApp *h = msg ? msg->h : NULL;
    bool barge = msg ? msg->barge_in : false;
    g_free(msg);
    if (!h || h->preview_mode || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) {
        return G_SOURCE_REMOVE;
    }
    /* Hard speaker-bleed echo guard for normal wakes; high-confidence barge-in overrides speaking cleanly! */
    if (!barge && h->tts && rosie_tts_in_echo_guard(h->tts, 600)) return G_SOURCE_REMOVE;
    hud_begin_handsfree_listen_ex(h, barge);
    return G_SOURCE_REMOVE;
}

static void on_wake_triggered(float score, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    bool barge_in = false;
    if (h->tts && rosie_tts_in_echo_guard(h->tts, 600)) {
        g_mutex_lock(&h->cfg_mu);
        double wthr = h->cfg.wake_threshold;
        g_mutex_unlock(&h->cfg_mu);
        float barge_thresh = (float)wthr + 0.16f;
        if (barge_thresh < 0.72f) barge_thresh = 0.72f;
        if (barge_thresh > 0.92f) barge_thresh = 0.92f;
        if (rosie_tts_is_speaking(h->tts) && score >= barge_thresh) {
            barge_in = true;
            fprintf(stderr, "rosie: voice barge-in triggered (score=%.2f >= %.2f)\n",
                    (double)score, (double)barge_thresh);
            fflush(stderr);
        } else {
            return;
        }
    } else {
        fprintf(stderr, "rosie: wake-word triggered (score=%.2f)\n", (double)score);
        fflush(stderr);
    }
    WakeTriggerMsg *msg = g_new0(WakeTriggerMsg, 1);
    msg->h        = h;
    msg->barge_in = barge_in;
    g_idle_add_full(G_PRIORITY_DEFAULT, on_wake_trigger_main, msg, NULL);
}

static void hud_sync_wake_listener(HudApp *h) {
    if (!h || h->preview_mode || !h->wake) return;
    bool muted = g_file_test(h->paths.wake_muted, G_FILE_TEST_EXISTS);
    bool mtg_active = (h->meeting != NULL && vox_meeting_is_active(h->meeting));
    bool should_run = h->cfg.wake_enabled && !muted && !mtg_active &&
                      h->asr_state == VOX_ASR_IDLE && !vox_is_paused(&h->paths);
    if (should_run && !h->wake_running) {
        h->wake_running = vox_wake_backend()->start(h->wake, &h->cfg, on_wake_triggered, h);
    } else if (!should_run && h->wake_running) {
        vox_wake_backend()->stop(h->wake);
        h->wake_running = false;
    }
}

static void hud_apply_click_through(GtkWidget *win, gpointer userdata) {
    (void)userdata;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(win));
    if (!surface) return;
    /* Empty cairo_region tells the Wayland compositor to pass all pointer clicks through. */
    cairo_region_t *empty = cairo_region_create();
    gdk_surface_set_input_region(surface, empty);
    cairo_region_destroy(empty);
}

/* Parse live_preview.json ([{"t":"word","a":0.3,"p":0.6,"b":0.4},...]) into VoxCaption. */
static void hud_load_kinetic_json(HudApp *h) {
    g_autofree char *raw = vox_read_trimmed(h->paths.live_preview_json);
    if (!raw) return;

    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, raw, -1, NULL)) return;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_ARRAY(root)) return;
    JsonArray *arr = json_node_get_array(root);
    guint len = json_array_get_length(arr);
    if (len == 0) return;

    g_autoptr(GArray) items = g_array_sized_new(FALSE, FALSE, sizeof(VoxCaptionWordInput), len);
    for (guint i = 0; i < len; i++) {
        JsonObject *o = json_array_get_object_element(arr, i);
        if (!o || !json_object_has_member(o, "t")) continue;
        VoxCaptionWordInput w = {
            .text    = json_object_get_string_member(o, "t"),
            .u_start = json_object_has_member(o, "a") ? (float)json_object_get_double_member(o, "a") : 0.45f,
            .u_peak  = json_object_has_member(o, "p") ? (float)json_object_get_double_member(o, "p") : 0.45f,
            .u_end   = json_object_has_member(o, "b") ? (float)json_object_get_double_member(o, "b") : 0.45f,
        };
        if (w.text && *w.text) g_array_append_val(items, w);
    }
    if (items->len > 0) {
        vox_caption_set_mapping(
            h->caption,
            h->cfg.preview_expr_min_px,
            h->cfg.preview_expr_max_px,
            h->cfg.preview_expr_curve
        );
        vox_caption_set_kinetic(
            h->caption,
            &g_array_index(items, VoxCaptionWordInput, 0),
            items->len,
            h->cfg.preview_expressive
        );
    }
}

static void hud_set_mode_css(HudApp *h, VoxDisplayMode mode) {
    static const char *const kClasses[] = {"recording", "paused", "transcribing", "done", "warning"};
    for (size_t i = 0; i < G_N_ELEMENTS(kClasses); i++) {
        gtk_widget_remove_css_class(h->shell, kClasses[i]);
        gtk_widget_remove_css_class(h->status_label, kClasses[i]);
    }
    const char *cls = NULL;
    switch (mode) {
        case VOX_MODE_RECORDING:    cls = "recording";    break;
        case VOX_MODE_PAUSED:       cls = "paused";       break;
        case VOX_MODE_TRANSCRIBING: cls = "transcribing"; break;
        case VOX_MODE_DONE:         cls = "done";         break;
        case VOX_MODE_WARNING:      cls = "warning";      break;
        case VOX_MODE_HIDDEN:
        default: break;
    }
    if (cls) {
        gtk_widget_add_css_class(h->shell, cls);
        gtk_widget_add_css_class(h->status_label, cls);
    }
}

static void hud_apply_position(HudApp *h) {
    GtkWindow *win = GTK_WINDOW(h->win);
    VoxPosition pos = h->cfg.position;
    int em = h->cfg.edge_margin_px;
    int sm = h->cfg.side_margin_px;

    rosie_overlay_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    false);
    rosie_overlay_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, false);
    rosie_overlay_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   false);
    rosie_overlay_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  false);
    rosie_overlay_set_margin(win, GTK_LAYER_SHELL_EDGE_TOP,    0);
    rosie_overlay_set_margin(win, GTK_LAYER_SHELL_EDGE_BOTTOM, 0);
    rosie_overlay_set_margin(win, GTK_LAYER_SHELL_EDGE_LEFT,   0);
    rosie_overlay_set_margin(win, GTK_LAYER_SHELL_EDGE_RIGHT,  0);

    gtk_widget_set_margin_top(h->wrapper, 0);
    gtk_widget_set_margin_bottom(h->wrapper, 0);
    gtk_widget_set_margin_start(h->wrapper, 0);
    gtk_widget_set_margin_end(h->wrapper, 0);

    if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
        rosie_overlay_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
        if (pos == VOX_POS_BOTTOM_LEFT)  rosie_overlay_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  true);
        if (pos == VOX_POS_BOTTOM_RIGHT) rosie_overlay_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, true);
        gtk_widget_set_size_request(h->overlay, HORIZ_SURF_WIDTH, HORIZ_SURF_HEIGHT);
        gtk_widget_set_size_request(h->glow_area, HORIZ_SURF_WIDTH, HORIZ_SURF_HEIGHT);
        gtk_window_set_default_size(win, HORIZ_SURF_WIDTH, HORIZ_SURF_HEIGHT);
        gtk_widget_set_valign(h->wrapper, GTK_ALIGN_END);
        gtk_widget_set_margin_bottom(h->wrapper, em);
        if (pos == VOX_POS_BOTTOM_LEFT) {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(h->wrapper, sm);
        } else if (pos == VOX_POS_BOTTOM_RIGHT) {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(h->wrapper, sm);
        } else {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_CENTER);
        }

    } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        rosie_overlay_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP, true);
        if (pos == VOX_POS_TOP_LEFT)  rosie_overlay_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  true);
        if (pos == VOX_POS_TOP_RIGHT) rosie_overlay_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, true);
        gtk_widget_set_size_request(h->overlay, HORIZ_SURF_WIDTH, HORIZ_SURF_HEIGHT);
        gtk_widget_set_size_request(h->glow_area, HORIZ_SURF_WIDTH, HORIZ_SURF_HEIGHT);
        gtk_window_set_default_size(win, HORIZ_SURF_WIDTH, HORIZ_SURF_HEIGHT);
        gtk_widget_set_valign(h->wrapper, GTK_ALIGN_START);
        gtk_widget_set_margin_top(h->wrapper, em);
        if (pos == VOX_POS_TOP_LEFT) {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(h->wrapper, sm);
        } else if (pos == VOX_POS_TOP_RIGHT) {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(h->wrapper, sm);
        } else {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_CENTER);
        }

    } else {
        gtk_widget_set_size_request(h->overlay, CENTER_SURF_WIDTH, CENTER_SURF_HEIGHT);
        gtk_widget_set_size_request(h->glow_area, CENTER_SURF_WIDTH, CENTER_SURF_HEIGHT);
        gtk_window_set_default_size(win, CENTER_SURF_WIDTH, CENTER_SURF_HEIGHT);
        gtk_widget_set_halign(h->wrapper, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(h->wrapper, GTK_ALIGN_CENTER);
    }
}

static void hud_reload_configs_if_changed(HudApp *h) {
    int64_t mt_colors = vox_file_mtime_us(h->colors_path);
    if (mt_colors > h->colors_mtime) {
        h->colors_mtime = mt_colors;
        vox_theme_load(&h->theme, h->colors_path);
        g_autofree char *css = vox_theme_build_css(&h->theme);
        gtk_css_provider_load_from_string(h->css_provider, css);
    }
    int64_t mt_cfg = vox_file_mtime_us(h->config_path);
    if (mt_cfg > h->config_mtime) {
        h->config_mtime = mt_cfg;
        VoxPosition old_pos    = h->cfg.position;
        int         old_em     = h->cfg.edge_margin_px;
        int         old_sm     = h->cfg.side_margin_px;
        double      old_wthr   = h->cfg.wake_threshold;
        int         old_wcd    = h->cfg.wake_cooldown_ms;
        bool        old_wver   = h->cfg.wake_verify_audio;
        bool        old_tts_en = h->cfg.tts_enabled;
        bool        old_rem_en = h->cfg.remote_enabled;
        g_autofree char *old_tts_eng = g_strdup(h->cfg.tts_engine ? h->cfg.tts_engine : "supertonic3");
        g_autofree char *old_wmod = g_strdup(h->cfg.wake_model ? h->cfg.wake_model : "");

        /* C-10: Load into a fresh config off-lock, then swap atomically under cfg_mu so
         * background server/wake readers cloning h->cfg never see freed char* pointers! */
        VoxConfig new_cfg;
        memset(&new_cfg, 0, sizeof(new_cfg));
        vox_config_load(&new_cfg, h->config_path, h->position_override, h->palette_override);
        g_mutex_lock(&h->cfg_mu);
        VoxConfig old_cfg = h->cfg;
        h->cfg = new_cfg;
        g_mutex_unlock(&h->cfg_mu);
        vox_config_clear(&old_cfg);

        h->max_duration_secs = h->cfg.asr_max_duration_secs;
        h->auto_hide_secs    = h->cfg.auto_hide_secs;
        vox_caption_set_mapping(
            h->caption,
            h->cfg.preview_expr_min_px,
            h->cfg.preview_expr_max_px,
            h->cfg.preview_expr_curve
        );
        if (h->cfg.position != old_pos || h->cfg.edge_margin_px != old_em || h->cfg.side_margin_px != old_sm) {
            h->last_edge_margin = -1;
            hud_apply_position(h);
        }
        hud_sync_shell_visibility(h);
        if (h->asr_daemon && vox_asr_backend()->daemon_reload) {
            vox_asr_backend()->daemon_reload(h->asr_daemon, &h->cfg);
        }
        /* Restart active wake listener immediately if sensitivity/cooldown/verify/model changed! */
        bool wake_params_changed =
            fabs(h->cfg.wake_threshold - old_wthr) > 1e-4 ||
            h->cfg.wake_cooldown_ms != old_wcd ||
            h->cfg.wake_verify_audio != old_wver ||
            g_strcmp0(h->cfg.wake_model ? h->cfg.wake_model : "", old_wmod) != 0;
        if (h->wake && h->wake_running && wake_params_changed) {
            vox_wake_backend()->stop(h->wake);
            h->wake_running = false;
        }
        hud_sync_wake_listener(h);
        hud_sync_network_server(h);
        hud_sync_remote_client(h);
        vox_compositor_sync_shortcuts(&h->cfg);
        if (h->meeting)     vox_meeting_engine_reload_config(h->meeting, &h->cfg);
        if (h->meeting_hud) vox_meeting_hud_reload_theme(h->meeting_hud, &h->cfg, &h->theme);
        if (h->agent)       rosie_linux_agent_update_config(h->agent, &h->cfg);
        if (h->agent_hud)   vox_agent_hud_update_theme(h->agent_hud, &h->cfg, &h->theme);
        if (h->chat_hud)    rosie_chat_hud_update_theme(h->chat_hud, &h->cfg, &h->theme);
        if (h->cu_radar)    rosie_cu_radar_set_enabled(h->cu_radar, h->cfg.debug_cu_radar);
#ifdef ROSIE_HAS_MTMD
        /* H-16: When switching into thin-client remote mode, release local Gemma VRAM off-main-thread. */
        if (!old_rem_en && h->cfg.remote_enabled) {
            (void)hud_spawn_tracked_thread(h, "rosie-gemma-vram", hud_async_unload_gemma_thread, NULL);
        }
#else
        (void)old_rem_en;
#endif

        /* H-16: Release old GPU TTS worker VRAM asynchronously on a tracked worker thread so
         * hot-reloading TTS settings never stalls the GTK main thread! */
        const char *new_tts_eng = (h->cfg.tts_engine && *h->cfg.tts_engine) ? h->cfg.tts_engine : "supertonic3";
        bool tts_changed = (old_tts_en != h->cfg.tts_enabled) || (g_ascii_strcasecmp(old_tts_eng, new_tts_eng) != 0);
        if (tts_changed) {
            if (old_tts_en && g_ascii_strcasecmp(old_tts_eng, "supertonic3") != 0 &&
                (!h->cfg.tts_enabled || g_ascii_strcasecmp(old_tts_eng, new_tts_eng) != 0)) {
                char *eng_copy = rosie_strdup(old_tts_eng);
                if (eng_copy && !hud_spawn_tracked_thread(h, "rosie-tts-vram",
                                                          hud_async_release_tts_vram_thread, eng_copy)) {
                    hud_async_release_tts_vram_thread(eng_copy);
                }
            }
            if (h->tts) {
                rosie_tts_set_engine(h->tts, new_tts_eng);
                if (h->cfg.tts_enabled) rosie_tts_prewarm_async(h->tts, &h->cfg);
            }
        }
    }
}

static void on_config_dir_changed(
    GFileMonitor *mon, GFile *file, GFile *other, GFileMonitorEvent ev, gpointer userdata
) {
    (void)mon; (void)file; (void)other;
    if (ev == G_FILE_MONITOR_EVENT_CHANGED ||
        ev == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT ||
        ev == G_FILE_MONITOR_EVENT_MOVED_IN ||
        ev == G_FILE_MONITOR_EVENT_CREATED) {
        hud_reload_configs_if_changed((HudApp *)userdata);
    }
}

static void hud_apply_edge_margin(HudApp *h, int margin_px) {
    if (margin_px == h->last_edge_margin) return;
    h->last_edge_margin = margin_px;
    VoxPosition pos = h->cfg.position;
    if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
        gtk_widget_set_margin_bottom(h->wrapper, margin_px);
    } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        gtk_widget_set_margin_top(h->wrapper, margin_px);
    }
}

static void hud_show_window(HudApp *h) {
    h->target_opacity = 1.0;
    hud_sync_shell_visibility(h);
    if (!gtk_widget_get_visible(h->win)) {
        /* Start gently tucked near the screen edge so the pill glides up out of the
         * bezel-welded bloom with zero cut line!
         */
        vox_spring_reset(&h->enter_spring, 0.0);
        h->last_edge_margin = -1;
        hud_apply_edge_margin(h, MAX(4, h->cfg.edge_margin_px - 20));
        gtk_widget_set_visible(h->win, TRUE);
    }
    hud_apply_click_through(h->win, NULL);
    hud_ensure_ticking(h);
}

static void hud_enter_paused(HudApp *h) {
    int64_t now = g_get_monotonic_time();
    if (h->mode == VOX_MODE_RECORDING) {
        h->accumulated_secs += fmax(0.0, (double)(now - h->record_started_us) / 1e6);
    }
    h->mode = VOX_MODE_PAUSED;
    h->mode_started_us = now;
    h->auto_hide_secs = 0.0;
    hud_play_sfx(h, ROSIE_SFX_PAUSE);
    hud_set_mode_css(h, VOX_MODE_PAUSED);

    char tbuf[16];
    int total = (int)h->accumulated_secs;
    snprintf(tbuf, sizeof(tbuf), "%d:%02d", total / 60, total % 60);
    gtk_label_set_text(GTK_LABEL(h->timer_label), tbuf);
    gtk_widget_remove_css_class(h->timer_label, "warn-near");
    gtk_widget_set_visible(h->timer_label, TRUE);

    gtk_label_set_text(GTK_LABEL(h->status_label), "Paused");
    gtk_widget_remove_css_class(h->status_label, "edit");
    gtk_widget_set_visible(h->status_label, TRUE);
    gtk_widget_set_visible(h->wave_overlay, FALSE);
    gtk_widget_set_visible(h->proc_label, FALSE);
    gtk_widget_set_visible(h->lang_area, FALSE);
    gtk_label_set_text(GTK_LABEL(h->chip_label), "2× RCtrl resume");
    gtk_widget_set_visible(h->chip_label, TRUE);
    gtk_widget_set_visible(h->warn_label, FALSE);
    gtk_widget_set_visible(h->progress_area, FALSE);

    g_autofree char *buf = vox_read_trimmed(h->paths.pause_buffer);
    if (buf) {
        vox_caption_set_plain(h->caption, buf, VOX_CAP_SETTLING);
    } else if (vox_caption_has_text(h->caption)) {
        /* Keep existing live caption gently visible while the paused chunk finishes transcribing! */
        vox_caption_set_mode(h->caption, VOX_CAP_SETTLING);
    }
    hud_show_window(h);
}

static void hud_show_lang_switch(HudApp *h, const char *from_code, const char *to_code) {
    if (!to_code || !*to_code) return;
    /* Language switch is only allowed when no session is active on disk. */
    VoxAsrState real_st = vox_asr_backend()->get_state(&h->paths);
    if (vox_is_paused(&h->paths) || real_st == VOX_ASR_RECORDING || real_st == VOX_ASR_TRANSCRIBING) {
        return;
    }

    g_free(h->prev_lang);
    h->prev_lang = g_strdup(from_code ? from_code : "");
    g_free(h->active_lang);
    h->active_lang = g_strdup(to_code);
    vox_spring_reset(&h->lang_spring, 0.0);

    h->mode = VOX_MODE_LANG_SWITCH;
    h->mode_started_us = g_get_monotonic_time();
    h->auto_hide_secs  = 1.50;
    hud_set_mode_css(h, VOX_MODE_LANG_SWITCH);
    gtk_widget_set_visible(h->timer_label, FALSE);
    gtk_widget_set_visible(h->status_label, FALSE);
    gtk_widget_set_visible(h->wave_overlay, FALSE);
    gtk_widget_set_visible(h->proc_label, FALSE);
    gtk_widget_set_visible(h->chip_label, FALSE);
    gtk_widget_set_visible(h->warn_label, FALSE);
    gtk_widget_set_visible(h->progress_area, FALSE);
    gtk_widget_set_visible(h->lang_area, TRUE);
    vox_caption_clear(h->caption);
    hud_show_window(h);
}

static void hud_show_warning(HudApp *h, const char *title, const char *detail) {
    h->mode = VOX_MODE_WARNING;
    h->mode_started_us = g_get_monotonic_time();
    h->auto_hide_secs = 4.2;
    g_free(h->mascot_warn_text);
    h->mascot_warn_text = g_strdup((detail && *detail) ? detail : ((title && *title) ? title : "Notice"));
    hud_set_mode_css(h, VOX_MODE_WARNING);
    gtk_widget_set_visible(h->timer_label, FALSE);
    gtk_label_set_text(GTK_LABEL(h->status_label), (title && *title) ? title : "Notice");
    gtk_widget_remove_css_class(h->status_label, "edit");
    gtk_widget_set_visible(h->status_label, TRUE);
    gtk_widget_set_visible(h->wave_overlay, FALSE);
    gtk_widget_set_visible(h->proc_label, FALSE);
    gtk_widget_set_visible(h->lang_area, FALSE);
    gtk_widget_set_visible(h->chip_label, FALSE);
    vox_caption_clear(h->caption);
    if (detail && *detail) {
        gtk_label_set_text(GTK_LABEL(h->warn_label), detail);
        gtk_widget_set_visible(h->warn_label, TRUE);
    } else {
        gtk_widget_set_visible(h->warn_label, FALSE);
    }
    gtk_widget_set_visible(h->progress_area, TRUE);
    hud_show_window(h);
}

static void hud_check_routed_notice(HudApp *h) {
    int64_t mt = vox_file_mtime_us(h->paths.last_notice);
    if (mt <= h->last_notice_mtime) return;
    h->last_notice_mtime = mt;

    g_autofree char *raw = vox_read_trimmed(h->paths.last_notice);
    if (!raw) return;

    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, raw, -1, NULL)) return;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return;
    JsonObject *obj = json_node_get_object(root);

    const char *summary = json_object_has_member(obj, "summary") ? json_object_get_string_member(obj, "summary") : "";
    const char *body    = json_object_has_member(obj, "body")    ? json_object_get_string_member(obj, "body")    : "";
    if ((!summary || !*summary) && (!body || !*body)) return;

    /* Trim verbose CLI hint from Voxtype limit messages for a crisp HUD banner. */
    g_autofree char *clean_body = g_strdup(body ? body : "");
    char *hint = strstr(clean_body, "To record longer:");
    if (hint) *hint = '\0';
    g_strstrip(clean_body);

    if (h->mode == VOX_MODE_RECORDING || h->mode == VOX_MODE_TRANSCRIBING) {
        gtk_label_set_text(GTK_LABEL(h->warn_label), *clean_body ? clean_body : summary);
        gtk_widget_set_visible(h->warn_label, TRUE);
    } else {
        hud_show_warning(h, summary, clean_body);
    }
}

static void hud_on_asr_state(HudApp *h, VoxAsrState next) {
    VoxAsrState prev_asr = h->asr_state;
    VoxDisplayMode prev_mode = h->mode;
    h->asr_state = next;
    int64_t now = g_get_monotonic_time();
    hud_reload_configs_if_changed(h);

    if (next == VOX_ASR_RECORDING) {
        if (h->tts) rosie_tts_stop(h->tts);
        h->mascot_cancel_flash = false;
        /* Pause playing media (YouTube/Spotify/etc.) cleanly while dictating; resumed on IDLE. */
        if (!h->preview_mode && h->cfg.audio_auto_pause_media) {
            rosie_media_pause_if_playing();
        }
        /* Always sync active_lang from disk before painting or launching live preview so the
         * HUD theme color and Whisper preview language are guaranteed 100% identical!
         */
        g_free(h->active_lang);
        h->active_lang = vox_active_language(&h->paths, &h->cfg);

        /* Async warm-up ping on a background thread (rate-limited to every 30s) so the
         * LLM is already hot in VRAM by the time the user finishes speaking.
         */
        if (!h->preview_mode && (now - h->last_warmup_us) >= 30LL * 1000000LL) {
            h->last_warmup_us = now;
            vox_llm_backend()->warmup(&h->cfg);
        }
        g_unlink(h->paths.live_preview);
        g_unlink(h->paths.live_preview_json);
        g_unlink(h->paths.stream_text);
        g_unlink(h->paths.auto_submit);
        h->submit_mode   = false;
        h->streaming_llm = false;

        /* Seamless pause-resume: if pause_buffer.txt exists (or resuming from PAUSED), keep
         * all previously spoken text on screen and continue the timer instead of starting at 0!
         */
        g_autofree char *pbuf = vox_read_trimmed(h->paths.pause_buffer);
        bool resuming = (h->mode == VOX_MODE_PAUSED || pbuf != NULL);
        if (!resuming) {
            h->accumulated_secs = 0.0;
            vox_caption_clear(h->caption);
            if (hud_mascot_active(h)) {
                rosie_mascot_trigger_wake(&h->mascot);
            }
        } else if (pbuf) {
            vox_caption_set_plain(h->caption, pbuf, VOX_CAP_KINETIC);
        } else if (vox_caption_has_text(h->caption)) {
            vox_caption_set_mode(h->caption, VOX_CAP_KINETIC);
        }
        h->max_duration_secs = vox_asr_backend()->max_duration_secs();
        if (h->meeting) vox_meeting_set_dictation_duck(h->meeting, true);
        h->mode = VOX_MODE_RECORDING;
        h->edit_mode = g_file_test(h->paths.edit_selection, G_FILE_TEST_EXISTS);
        h->translate_mode = !h->edit_mode && g_file_test(h->paths.translate_mode, G_FILE_TEST_EXISTS);
        h->record_started_us = now;
        h->mode_started_us = now;
        h->auto_hide_secs = 0.0;
        h->transcribe_start_mtime = vox_file_mtime_us(h->paths.last_text);

        /* Arm auto-stop on silence for wake-word sessions (and toggle sessions if configured). */
        bool is_wake_sess = g_file_test(h->paths.wake_session, G_FILE_TEST_EXISTS);
        if (!is_wake_sess) {
            hud_play_sfx(h, h->translate_mode ? ROSIE_SFX_TRANSLATE : ROSIE_SFX_START);
        }
        h->auto_stop_active       = h->cfg.auto_stop_enabled && (is_wake_sess || h->cfg.auto_stop_on_toggle);
        h->auto_stop_heard_speech = false;
        h->auto_stop_fired        = false;
        h->auto_stop_last_speech_us = now;
        hud_sync_wake_listener(h);

        memset(h->raw_levels, 0, sizeof(h->raw_levels));
        for (size_t i = 0; i < NUM_BARS; i++) vox_spring_reset(&h->bar_springs[i], 0.08);
        vox_spring_reset(&h->vol_spring, 0.0);
        h->current_db = -90.0;

        hud_set_mode_css(h, VOX_MODE_RECORDING);
        char tbuf[16];
        int total = (int)h->accumulated_secs;
        h->last_timer_sec = total;
        snprintf(tbuf, sizeof(tbuf), "%d:%02d", total / 60, total % 60);
        gtk_label_set_text(GTK_LABEL(h->timer_label), tbuf);
        gtk_widget_remove_css_class(h->timer_label, "warn-near");
        gtk_widget_set_visible(h->timer_label, TRUE);
        if (h->edit_mode) {
            gtk_label_set_text(GTK_LABEL(h->status_label), "Edit");
            gtk_widget_add_css_class(h->status_label, "edit");
            gtk_widget_set_visible(h->status_label, TRUE);
        } else if (h->translate_mode) {
            const char *tgt = rosie_config_resolve_translate_target(&h->cfg, h->active_lang);
            char tlbl[24];
            snprintf(tlbl, sizeof(tlbl), "→ %s", tgt ? tgt : "en");
            for (char *p = tlbl; *p; p++) { if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A'); }
            gtk_label_set_text(GTK_LABEL(h->status_label), tlbl);
            gtk_widget_remove_css_class(h->status_label, "edit");
            gtk_widget_set_visible(h->status_label, TRUE);
        } else {
            gtk_widget_remove_css_class(h->status_label, "edit");
            gtk_widget_set_visible(h->status_label, FALSE);
        }
        gtk_widget_set_visible(h->wave_overlay, TRUE);
        gtk_widget_set_visible(h->proc_label, FALSE);
        gtk_widget_set_visible(h->lang_area, FALSE);
        gtk_widget_set_visible(h->chip_label, FALSE);
        gtk_widget_set_visible(h->warn_label, FALSE);
        gtk_widget_set_visible(h->progress_area, FALSE);
        if (h->agent && rosie_linux_agent_is_chatting(h->agent) &&
            h->chat_hud && rosie_chat_hud_is_visible(h->chat_hud)) {
            rosie_linux_agent_chat_set_phase(h->agent, ROSIE_CHAT_PHASE_LISTENING);
            h->target_opacity = 0.0;
        } else {
            hud_show_window(h);
        }

        /* Start passive live-caption preview tap ONLY when an external ASR daemon (Voxtype)
         * is used. When ASR_BACKEND=builtin is active, it feeds preview directly from its single mic stream!
         */
        if (!h->preview_mode && h->preview && !h->asr_daemon) {
            vox_preview_backend()->start(h->preview, &h->cfg, &h->paths);
        }

    } else if (next == VOX_ASR_TRANSCRIBING) {
        /* Release mic immediately, keeping the last kinetic preview calmly visible until LLM streams! */
        if (h->preview) {
            vox_preview_backend()->stop(h->preview);
        }
        if (vox_is_paused(&h->paths)) {
            hud_enter_paused(h);
            return;
        }
        h->mode = VOX_MODE_TRANSCRIBING;
        h->mode_started_us = now;
        h->auto_hide_secs = 0.0;
        h->streaming_llm = false;
        h->submit_mode = g_file_test(h->paths.auto_submit, G_FILE_TEST_EXISTS);
        hud_set_mode_css(h, VOX_MODE_TRANSCRIBING);
        gtk_widget_set_visible(h->timer_label, FALSE);
        gtk_widget_set_visible(h->status_label, FALSE);
        gtk_widget_set_visible(h->wave_overlay, TRUE);
        gtk_label_set_text(GTK_LABEL(h->proc_label),
                           h->edit_mode ? "Editing"
                                        : (h->translate_mode ? "Translating"
                                                             : (h->submit_mode ? "Sending" : "Transcribing")));
        if (h->edit_mode) gtk_widget_add_css_class(h->proc_label, "edit");
        else              gtk_widget_remove_css_class(h->proc_label, "edit");
        gtk_widget_set_visible(h->proc_label, TRUE);
        gtk_widget_set_visible(h->lang_area, FALSE);
        gtk_widget_set_visible(h->chip_label, FALSE);
        /* Zero-flicker handoff: gently dim existing kinetic caption until 1st LLM token arrives. */
        if (vox_caption_has_text(h->caption)) {
            vox_caption_set_mode(h->caption, VOX_CAP_SETTLING);
        }
        gtk_widget_set_visible(h->progress_area, FALSE);
        if (h->agent && rosie_linux_agent_is_chatting(h->agent) &&
            h->chat_hud && rosie_chat_hud_is_visible(h->chat_hud)) {
            rosie_chat_hud_set_audio_level(h->chat_hud, 0.0);
            rosie_linux_agent_chat_set_phase(h->agent, ROSIE_CHAT_PHASE_THINKING);
            h->target_opacity = 0.0;
        } else {
            hud_show_window(h);
        }

    } else if (next == VOX_ASR_IDLE) {
        if (h->preview) {
            vox_preview_backend()->stop(h->preview);
        }
        if (vox_is_paused(&h->paths)) {
            hud_enter_paused(h);
            return;
        }
        bool was_auto_stop = h->auto_stop_active;
        bool heard_speech  = h->auto_stop_heard_speech;
        h->edit_mode        = false;
        h->translate_mode   = false;
        h->submit_mode      = false;
        h->streaming_llm    = false;
        h->auto_stop_active = false;
        h->auto_stop_fired  = false;
        h->accumulated_secs = 0.0;
        if (h->chat_hud) rosie_chat_hud_set_audio_level(h->chat_hud, 0.0);
        g_unlink(h->paths.wake_session);
        /* If continuous voice chat auto-opened the mic and timed out with zero speech (user
         * finished chatting and walked away), cleanly close chat mode while preserving the
         * 15-minute memory in RAM so future dictations are NEVER hijacked! */
        if (h->agent && rosie_linux_agent_is_chatting(h->agent) &&
            was_auto_stop && !heard_speech && prev_asr == VOX_ASR_RECORDING) {
            RosieAgentState ast = rosie_linux_agent_get_state(h->agent);
            if (ast != ROSIE_AGENT_RUNNING && ast != ROSIE_AGENT_WATCHING) {
                rosie_linux_agent_chat_end(h->agent);
            }
        }
        /* Resume ONLY the media players that Rosie itself paused! */
        if (!h->preview_mode) {
            rosie_media_resume_paused();
        }

        /* If an opt-in voice command switched language during post-processing, play the flip now! */
        g_autofree char *disk_lang = vox_read_trimmed(h->paths.active_lang);
        if (disk_lang && g_strcmp0(disk_lang, h->active_lang) != 0) {
            g_autofree char *old = g_strdup(h->active_lang ? h->active_lang : h->cfg.primary_language);
            hud_show_lang_switch(h, old, disk_lang);
        } else if (h->mode != VOX_MODE_WARNING && h->mode != VOX_MODE_LANG_SWITCH) {
            bool delivered = (prev_asr == VOX_ASR_TRANSCRIBING &&
                              vox_file_mtime_us(h->paths.last_text) > h->transcribe_start_mtime);
            bool cancelled = (!delivered && (prev_asr == VOX_ASR_RECORDING || prev_asr == VOX_ASR_TRANSCRIBING ||
                                             prev_mode == VOX_MODE_PAUSED));
            if (cancelled) hud_scrub_and_unlink_file(h->paths.edit_selection);
            if (delivered)      hud_play_sfx(h, ROSIE_SFX_SENT);
            else if (cancelled) hud_play_sfx(h, ROSIE_SFX_CANCEL);

            if (hud_mascot_active(h)) {
                if (delivered) {
                    /* Joyful Sage ✓ sequential pen-stroke & proud bounce before gliding out! */
                    h->mode = VOX_MODE_DONE;
                    h->mascot_cancel_flash = false;
                    h->mode_started_us = now;
                    h->auto_hide_secs  = 0.85;
                    vox_caption_clear(h->caption);
                    hud_show_window(h);
                } else if (cancelled) {
                    /* Brief crisp × nope-shake before gliding out! */
                    h->mode = VOX_MODE_DONE;
                    h->mascot_cancel_flash = true;
                    h->mode_started_us = now;
                    h->auto_hide_secs  = 0.55;
                    vox_caption_clear(h->caption);
                    hud_show_window(h);
                } else {
                    h->target_opacity = 0.0;
                }
            } else {
                /* Once transcription/paste finishes, dismiss cleanly — keep language toast & warnings visible! */
                h->target_opacity = 0.0;
            }
        }
        hud_sync_wake_listener(h);
        if (h->meeting) vox_meeting_set_dictation_duck(h->meeting, false);
    } else {
        if (h->meeting) vox_meeting_set_dictation_duck(h->meeting, false);
        if (h->preview) {
            vox_preview_backend()->stop(h->preview);
        }
        h->auto_stop_active = false;
        h->target_opacity = 0.0;
        hud_sync_wake_listener(h);
    }
}

/* ---------- C-06 Live Meeting/Playback Sync & Output Policy Helpers ---------- */

static void hud_sync_agent_live_flags(HudApp *h) {
    if (!h || !h->agent || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    bool mtg_now = (h->meeting != NULL && vox_meeting_is_active(h->meeting));
    bool prev_mtg = atomic_exchange_explicit(&h->agent_meeting_active, mtg_now, memory_order_acq_rel);
    if (mtg_now != prev_mtg) {
        rosie_linux_agent_set_meeting_active(h->agent, mtg_now);
        hud_sync_wake_listener(h);
        if (h->meeting_hud) vox_meeting_hud_tick(h->meeting_hud);
    }
    bool play_now = (h->tts != NULL && rosie_tts_is_speaking(h->tts));
    bool prev_play = atomic_exchange_explicit(&h->agent_playback_active, play_now, memory_order_acq_rel);
    if (play_now != prev_play) {
        rosie_linux_agent_set_playback_active(h->agent, play_now);
    }
}

static gboolean on_tts_playback_poll(gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) {
        if (h) h->playback_poll_id = 0;
        return G_SOURCE_REMOVE;
    }
    bool speaking = (h->tts != NULL && rosie_tts_is_speaking(h->tts));
    if (speaking) {
        if (h->agent && !atomic_exchange_explicit(&h->agent_playback_active, true, memory_order_acq_rel)) {
            rosie_linux_agent_set_playback_active(h->agent, true);
        }
        return G_SOURCE_CONTINUE;
    }
    if (h->agent && atomic_exchange_explicit(&h->agent_playback_active, false, memory_order_acq_rel)) {
        rosie_linux_agent_set_playback_active(h->agent, false);
    }
    h->playback_poll_id = 0;
    return G_SOURCE_REMOVE;
}

static void hud_note_tts_started(HudApp *h) {
    if (!h || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    if (h->agent && !atomic_exchange_explicit(&h->agent_playback_active, true, memory_order_acq_rel)) {
        rosie_linux_agent_set_playback_active(h->agent, true);
    }
    if (!h->playback_poll_id) {
        h->playback_poll_id = g_timeout_add(150, on_tts_playback_poll, h);
    }
}

static void hud_note_tts_stopped(HudApp *h) {
    if (!h) return;
    if (h->agent && atomic_exchange_explicit(&h->agent_playback_active, false, memory_order_acq_rel)) {
        rosie_linux_agent_set_playback_active(h->agent, false);
    }
}

static void hud_get_policy_tts_state(HudApp *h, const RosieTurnOutcome *outcome_opt,
                                     float *gain_out, bool *silent_out) {
    float gain = 1.0f;
    bool silent = false;
    if (outcome_opt) {
        gain   = outcome_opt->tts_gain;
        silent = outcome_opt->tts_text_only || outcome_opt->prefer_silent_display || (gain <= 0.001f);
    } else if (h) {
        g_mutex_lock(&h->policy_mu);
        gain   = h->policy_tts_gain;
        silent = h->policy_tts_text_only || h->policy_silent_display || (gain <= 0.001f);
        g_mutex_unlock(&h->policy_mu);
    }
    if (gain_out)   *gain_out   = gain;
    if (silent_out) *silent_out = silent;
}

static bool hud_tts_policy_speak(HudApp *h, const char *text, const char *lang,
                                 RosieTtsDoneCb on_done, void *userdata,
                                 const RosieTurnOutcome *outcome_opt) {
    if (!h || !h->tts || !text || !*text) return false;
    float gain = 1.0f;
    bool silent = false;
    hud_get_policy_tts_state(h, outcome_opt, &gain, &silent);
    if (silent) return false;

    VoxConfig tcfg = {0};
    if (!hud_clone_cfg(h, &tcfg) || !tcfg.tts_enabled) {
        vox_config_clear(&tcfg);
        return false;
    }
    if (gain > 0.001f && gain < 0.999f) {
        tcfg.tts_volume = CLAMP(tcfg.tts_volume * (double)gain, 0.05, 1.0);
    }
    bool started = rosie_tts_speak_async(h->tts, &tcfg, text, lang, on_done, userdata);
    vox_config_clear(&tcfg);
    if (started) hud_note_tts_started(h);
    return started;
}

static bool hud_tts_policy_enqueue(HudApp *h, const char *text, const char *lang,
                                   const RosieTurnOutcome *outcome_opt) {
    if (!h || !h->tts || !text || !*text) return false;
    float gain = 1.0f;
    bool silent = false;
    hud_get_policy_tts_state(h, outcome_opt, &gain, &silent);
    if (silent) return false;

    VoxConfig tcfg = {0};
    if (!hud_clone_cfg(h, &tcfg) || !tcfg.tts_enabled) {
        vox_config_clear(&tcfg);
        return false;
    }
    if (gain > 0.001f && gain < 0.999f) {
        tcfg.tts_volume = CLAMP(tcfg.tts_volume * (double)gain, 0.05, 1.0);
    }
    bool queued = rosie_tts_enqueue_async(h->tts, &tcfg, text, lang);
    vox_config_clear(&tcfg);
    if (queued) hud_note_tts_started(h);
    return queued;
}

typedef struct {
    HudApp          *h;
    RosiePrivacyHalo halo;
    bool             silent;
    bool             has_sfx;
    RosieSfxKind     sfx_cue;
} PrivacyPolicyUiMsg;

static gboolean on_privacy_policy_main(gpointer data) {
    PrivacyPolicyUiMsg *m = (PrivacyPolicyUiMsg *)data;
    if (m && m->h && !atomic_load_explicit(&m->h->shutting_down, memory_order_acquire)) {
        HudApp *h = m->h;
        if (m->silent && h->tts && rosie_tts_is_speaking(h->tts)) {
            rosie_tts_stop(h->tts);
            hud_note_tts_stopped(h);
        }
        if (m->has_sfx && !m->silent) {
            hud_play_sfx(h, m->sfx_cue);
        }
        if (h->glow_area && h->mode != VOX_MODE_HIDDEN) {
            gtk_widget_queue_draw(h->glow_area);
        }
    }
    free(m);
    return G_SOURCE_REMOVE;
}

static void hud_on_privacy_policy(const RosieTurnOutcome *outcome, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !outcome || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;

    g_mutex_lock(&h->policy_mu);
    h->policy_tts_gain       = outcome->tts_gain;
    h->policy_tts_text_only  = outcome->tts_text_only;
    h->policy_silent_display = outcome->prefer_silent_display;
    h->policy_halo           = outcome->halo;
    g_mutex_unlock(&h->policy_mu);

    PrivacyPolicyUiMsg *m = (PrivacyPolicyUiMsg *)calloc(1u, sizeof(*m));
    if (!m) return;
    m->h       = h;
    m->halo    = outcome->halo;
    m->silent  = outcome->tts_text_only || outcome->prefer_silent_display || (outcome->tts_gain <= 0.001f);
    m->has_sfx = outcome->has_sfx;
    m->sfx_cue = outcome->sfx_cue;
    g_idle_add_full(G_PRIORITY_DEFAULT, on_privacy_policy_main, m, NULL);
}

typedef struct {
    HudApp          *h;
    uint64_t         gen;
    bool             is_look_cursor;
    char             input[512];
    float           *voice_pcm;
    size_t           voice_n_pcm;
    float            voice_rms;
    bool             voice_echo_bleed;
    RosieChatReply   reply;
    RosieTurnOutcome outcome;
    bool             has_outcome;
    bool             ok;
} ChatWorkerTask;

typedef struct {
    HudApp   *h;
    uint64_t  gen;
    char      sentence[384];
    bool      is_cancel;
} ChatStreamTtsMsg;

static void hud_cancel_active_chat(HudApp *h, bool stop_agent) {
    if (!h) return;
    atomic_fetch_add_explicit(&h->chat_turn_gen, 1u, memory_order_acq_rel);
    if (h->agent) {
        if (stop_agent) rosie_linux_agent_stop(h->agent);
        rosie_linux_agent_cancel_chat(h->agent);
        rosie_linux_agent_chat_end(h->agent);
    }
    if (h->tts) {
        rosie_tts_stop(h->tts);
        hud_note_tts_stopped(h);
    }
    if (h->chat_hud) {
        rosie_chat_hud_force_hide(h->chat_hud);
    }
    if (h->paths.chat_state) {
        g_unlink(h->paths.chat_state);
    }
}

static gboolean on_chat_stream_tts_main(gpointer data) {
    ChatStreamTtsMsg *m = (ChatStreamTtsMsg *)data;
    if (m && m->h && !atomic_load_explicit(&m->h->shutting_down, memory_order_acquire) &&
        m->h->tts && m->h->cfg.tts_enabled) {
        if (m->is_cancel) {
            rosie_tts_stop(m->h->tts);
            hud_note_tts_stopped(m->h);
        } else if (m->sentence[0] &&
                   m->gen == atomic_load_explicit(&m->h->chat_turn_gen, memory_order_acquire)) {
            (void)hud_tts_policy_enqueue(m->h, m->sentence, "auto", NULL);
        }
    }
    free(m);
    return G_SOURCE_REMOVE;
}

static void on_chat_stream_tts(const char *sentence, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    ChatStreamTtsMsg *m = (ChatStreamTtsMsg *)calloc(1u, sizeof(*m));
    if (!m) return;
    m->h   = h;
    m->gen = atomic_load_explicit(&h->chat_turn_gen, memory_order_acquire);
    if (!sentence || !*sentence) {
        m->is_cancel = true;
    } else {
        rosie_strlcpy(m->sentence, sentence, sizeof(m->sentence));
    }
    g_idle_add_full(G_PRIORITY_DEFAULT, on_chat_stream_tts_main, m, NULL);
}

static bool hud_on_capture_veil(bool veiled, void *userdata);

static gboolean on_chat_worker_done_main(gpointer data) {
    ChatWorkerTask *t = (ChatWorkerTask *)data;
    if (t && t->h && !atomic_load_explicit(&t->h->shutting_down, memory_order_acquire)) {
        HudApp *h = t->h;
        hud_reap_finished_threads(h);
        if (t->gen != atomic_load_explicit(&h->chat_turn_gen, memory_order_acquire)) {
            if (t->voice_pcm) {
                rosie_secure_zero(t->voice_pcm, t->voice_n_pcm * sizeof(float));
                free(t->voice_pcm);
            }
            free(t);
            return G_SOURCE_REMOVE;
        }
        const RosieTurnOutcome *out_opt = t->has_outcome ? &t->outcome : NULL;
        bool policy_silent = false;
        hud_get_policy_tts_state(h, out_opt, NULL, &policy_silent);

        if (t->ok && t->reply.say[0]) {
            if (t->is_look_cursor) {
                hud_show_warning(h, "Rosie", t->reply.say);
            } else if ((t->reply.task[0] || t->reply.steer[0]) && h->chat_hud) {
                rosie_chat_hud_pulse_task_handoff(h->chat_hud);
            }
            if (h->tts && h->cfg.tts_enabled && !policy_silent) {
                bool auto_l = (!t->is_look_cursor && !t->reply.end_chat &&
                               h->agent && rosie_linux_agent_is_chatting(h->agent));
                if (!t->is_look_cursor && t->reply.streamed_spoken_len > 0u) {
                    size_t say_len = strlen(t->reply.say);
                    const char *tail = (t->reply.streamed_spoken_len < say_len)
                        ? (t->reply.say + t->reply.streamed_spoken_len) : "";
                    while (*tail == ' ') tail++;
                    if (*tail) {
                        (void)hud_tts_policy_enqueue(h, tail, "auto", out_opt);
                    }
                    rosie_tts_finish_stream(h->tts, auto_l ? on_tts_ask_done : NULL, h);
                } else {
                    if (!hud_tts_policy_speak(h, t->reply.say, "auto",
                                              auto_l ? on_tts_ask_done : NULL, h, out_opt) && auto_l) {
                        rosie_linux_agent_chat_set_phase(h->agent, ROSIE_CHAT_PHASE_LISTENING);
                    }
                }
            } else {
                if (h->tts) {
                    rosie_tts_finish_stream(h->tts, NULL, NULL);
                    hud_sync_agent_live_flags(h);
                }
                if (!t->is_look_cursor && !t->reply.end_chat &&
                    h->agent && rosie_linux_agent_is_chatting(h->agent)) {
                    rosie_linux_agent_chat_set_phase(h->agent, ROSIE_CHAT_PHASE_LISTENING);
                }
            }
        } else if (h->tts) {
            /* Always close any early streaming TTS turn cleanly if reply failed/aborted */
            rosie_tts_finish_stream(h->tts, NULL, NULL);
            hud_sync_agent_live_flags(h);
        }
    }
    if (t && t->voice_pcm) {
        rosie_secure_zero(t->voice_pcm, t->voice_n_pcm * sizeof(float));
        free(t->voice_pcm);
    }
    free(t);
    return G_SOURCE_REMOVE;
}

static gpointer chat_worker_thread(gpointer data) {
    ChatWorkerTask *t = (ChatWorkerTask *)data;
    if (t && t->h && !atomic_load_explicit(&t->h->shutting_down, memory_order_acquire) &&
        t->h->agent &&
        t->gen == atomic_load_explicit(&t->h->chat_turn_gen, memory_order_acquire)) {
        if (t->is_look_cursor) {
            t->ok = rosie_linux_agent_look_cursor(t->h->agent, t->input,
                                                  t->reply.say, sizeof(t->reply.say));
        } else {
            t->ok = rosie_linux_agent_chat_turn_ex(t->h->agent, t->input,
                                                   t->voice_pcm, t->voice_n_pcm,
                                                   t->voice_rms, t->voice_echo_bleed,
                                                   &t->reply, &t->outcome);
            t->has_outcome = true;
        }
    }
    if (t && t->voice_pcm) {
        rosie_secure_zero(t->voice_pcm, t->voice_n_pcm * sizeof(float));
        free(t->voice_pcm);
        t->voice_pcm = NULL;
        t->voice_n_pcm = 0u;
    }
    if (!t || !t->h || atomic_load_explicit(&t->h->shutting_down, memory_order_acquire)) {
        free(t);
        return NULL;
    }
    g_idle_add_full(G_PRIORITY_DEFAULT, on_chat_worker_done_main, t, NULL);
    return NULL;
}

static void hud_spawn_chat_or_look_ex(HudApp *h, bool is_look_cursor, bool from_voice, const char *text) {
    if (!h || !h->agent || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    if (h->tts && rosie_tts_is_speaking(h->tts)) {
        rosie_tts_stop(h->tts);
        hud_note_tts_stopped(h);
    }
    hud_sync_agent_live_flags(h);
    ChatWorkerTask *t = (ChatWorkerTask *)calloc(1, sizeof(ChatWorkerTask));
    if (!t) return;
    t->h   = h;
    t->gen = atomic_load_explicit(&h->chat_turn_gen, memory_order_acquire);
    t->is_look_cursor = is_look_cursor;
    rosie_strlcpy(t->input, text ? text : "", sizeof(t->input));
    if (from_voice && !is_look_cursor) {
        int64_t now_us = g_get_monotonic_time();
        g_mutex_lock(&h->voice_turn_mu);
        if (h->last_voice_pcm && h->last_voice_n_pcm > 0u &&
            (now_us - h->last_voice_ts_us) <= 20000000LL) {
            t->voice_pcm        = h->last_voice_pcm;
            t->voice_n_pcm      = h->last_voice_n_pcm;
            t->voice_rms        = h->last_voice_rms;
            t->voice_echo_bleed = h->last_voice_echo_bleed;
            h->last_voice_pcm        = NULL;
            h->last_voice_n_pcm      = 0u;
            h->last_voice_rms        = 0.0f;
            h->last_voice_echo_bleed = false;
            h->last_voice_ts_us      = 0;
        }
        g_mutex_unlock(&h->voice_turn_mu);
    }
    if (!hud_spawn_tracked_thread(h, "rosie-chat-turn", chat_worker_thread, t)) {
        if (t->voice_pcm) {
            rosie_secure_zero(t->voice_pcm, t->voice_n_pcm * sizeof(float));
            free(t->voice_pcm);
        }
        free(t);
    }
}

static void hud_spawn_chat_or_look(HudApp *h, bool is_look_cursor, const char *text) {
    hud_spawn_chat_or_look_ex(h, is_look_cursor, false, text);
}

/* Kernel inotify callback whenever any file in $XDG_RUNTIME_DIR/voxtype/ changes. */
static void on_runtime_dir_changed(
    GFileMonitor     *monitor,
    GFile            *file,
    GFile            *other_file,
    GFileMonitorEvent event_type,
    gpointer          userdata
) {
    (void)monitor;
    (void)other_file;
    if (event_type != G_FILE_MONITOR_EVENT_CHANGED &&
        event_type != G_FILE_MONITOR_EVENT_CREATED &&
        event_type != G_FILE_MONITOR_EVENT_MOVED_IN &&
        event_type != G_FILE_MONITOR_EVENT_DELETED) {
        return;
    }
    HudApp *h = (HudApp *)userdata;
    g_autofree char *name = g_file_get_basename(file);
    if (!name) return;

    if (g_strcmp0(name, "state") == 0) {
        VoxAsrState st = vox_asr_backend()->get_state(&h->paths);
        if (st != h->asr_state) {
            hud_on_asr_state(h, st);
        }
    } else if (g_strcmp0(name, "last_notice.json") == 0) {
        hud_check_routed_notice(h);
    } else if (g_strcmp0(name, "paused") == 0) {
        /* Only clear/hide if pause_buffer was also removed (cancel); when resuming, keep text & timer! */
        if (!vox_is_paused(&h->paths) &&
            !g_file_test(h->paths.pause_buffer, G_FILE_TEST_EXISTS) &&
            h->mode == VOX_MODE_PAUSED &&
            h->asr_state == VOX_ASR_IDLE) {
            h->accumulated_secs = 0.0;
            h->target_opacity = 0.0;
        }
    } else if (g_strcmp0(name, "active_lang") == 0) {
        g_autofree char *next_lang = vox_read_trimmed(h->paths.active_lang);
        if (next_lang && g_strcmp0(next_lang, h->active_lang) != 0) {
            hud_reload_configs_if_changed(h);
            g_autofree char *old = g_strdup(h->active_lang ? h->active_lang : h->cfg.primary_language);
            hud_show_lang_switch(h, old, next_lang);
        }
    } else if (g_strcmp0(name, "pause_buffer.txt") == 0 && h->mode == VOX_MODE_PAUSED) {
        g_autofree char *buf = vox_read_trimmed(h->paths.pause_buffer);
        if (buf) {
            vox_caption_set_plain(h->caption, buf, VOX_CAP_SETTLING);
        }
    } else if (g_strcmp0(name, "live_preview.json") == 0 && h->mode == VOX_MODE_RECORDING) {
        hud_load_kinetic_json(h);
    } else if (g_strcmp0(name, "live_preview.txt") == 0 && h->mode == VOX_MODE_RECORDING) {
        /* Plain-text fallback when an external tool writes live_preview.txt without JSON. */
        if (!g_file_test(h->paths.live_preview_json, G_FILE_TEST_EXISTS)) {
            g_autofree char *live = vox_read_trimmed(h->paths.live_preview);
            if (live) vox_caption_set_plain(h->caption, live, VOX_CAP_KINETIC);
        }
    } else if (g_strcmp0(name, "stream_text.txt") == 0 && h->mode == VOX_MODE_TRANSCRIBING) {
        /* Seamless handoff: smoothly replace kinetic preview the instant 1st LLM token arrives! */
        g_autofree char *streamed = vox_read_trimmed(h->paths.stream_text);
        if (streamed) {
            if (!h->streaming_llm) {
                h->streaming_llm = true;
                gtk_label_set_text(GTK_LABEL(h->proc_label), h->edit_mode ? "Editing" : "Polishing");
            }
            vox_caption_set_plain(h->caption, streamed, VOX_CAP_STREAMING);
        }
    } else if (g_strcmp0(name, "wake_muted") == 0) {
        hud_reload_configs_if_changed(h);
        hud_sync_wake_listener(h);
    } else if (g_strcmp0(name, "meeting.cmd") == 0 && h->meeting && h->meeting_hud) {
        g_autofree char *cmd = vox_read_trimmed(h->paths.meeting_cmd);
        g_unlink(h->paths.meeting_cmd);
        if (cmd && *cmd) {
            char *sp = strchr(cmd, ' ');
            const char *arg = NULL;
            if (sp) {
                *sp = '\0';
                arg = sp + 1;
                while (*arg == ' ') arg++;
                if (!*arg) arg = NULL;
            }
            if (g_ascii_strcasecmp(cmd, "hub-from-hub") == 0) {
                vox_meeting_hud_open_from_hub(h->meeting_hud);
            } else if (g_ascii_strcasecmp(cmd, "hub") == 0 || g_ascii_strcasecmp(cmd, "toggle") == 0) {
                vox_meeting_hud_toggle_hub(h->meeting_hud);
            } else if (g_ascii_strcasecmp(cmd, "start") == 0) {
                bool is_sys = (arg && g_ascii_strcasecmp(arg, "system") == 0);
                vox_meeting_start(h->meeting, is_sys ? ROSIE_MEETING_SYSTEM : ROSIE_MEETING_DUAL, arg != NULL);
                hud_sync_agent_live_flags(h);
                hud_sync_wake_listener(h);
                if (h->meeting_hud) vox_meeting_hud_tick(h->meeting_hud);
            } else if (g_ascii_strcasecmp(cmd, "system") == 0) {
                vox_meeting_start(h->meeting, ROSIE_MEETING_SYSTEM, true);
                hud_sync_agent_live_flags(h);
                hud_sync_wake_listener(h);
                if (h->meeting_hud) vox_meeting_hud_tick(h->meeting_hud);
            } else if (g_ascii_strcasecmp(cmd, "pause") == 0) {
                vox_meeting_toggle_pause(h->meeting);
            } else if (g_ascii_strcasecmp(cmd, "bookmark") == 0) {
                vox_meeting_trigger_bookmark(h->meeting);
            } else if (g_ascii_strcasecmp(cmd, "note") == 0) {
                if (arg) vox_meeting_add_note(h->meeting, arg);
                else     vox_meeting_hud_open_note(h->meeting_hud);
            } else if (g_ascii_strcasecmp(cmd, "ask") == 0) {
                if (arg) vox_meeting_ask(h->meeting, arg, 0);
                else     vox_meeting_hud_open_ask(h->meeting_hud);
            } else if (g_ascii_strcasecmp(cmd, "miss") == 0) {
                vox_meeting_ask(h->meeting, "Summarize what I just missed in 3 short bullets.", 120000);
            } else if (g_ascii_strcasecmp(cmd, "subtitles") == 0) {
                vox_meeting_cycle_subtitles(h->meeting);
            } else if (g_ascii_strcasecmp(cmd, "subtitles-start") == 0) {
                vox_meeting_start_subtitles(h->meeting);
                hud_sync_agent_live_flags(h);
            } else if (g_ascii_strcasecmp(cmd, "transcribe-pick") == 0) {
                vox_meeting_hud_open_file_picker(h->meeting_hud);
            } else if (g_ascii_strcasecmp(cmd, "stop") == 0 || g_ascii_strcasecmp(cmd, "finish") == 0) {
                if (arg) vox_meeting_finish(h->meeting, arg, NULL, NULL);
                else     vox_meeting_hud_open_finish(h->meeting_hud);
                hud_sync_agent_live_flags(h);
            } else if (g_ascii_strcasecmp(cmd, "cancel") == 0) {
                vox_meeting_cancel(h->meeting);
                hud_sync_agent_live_flags(h);
            } else if (g_ascii_strcasecmp(cmd, "rename-speaker") == 0 && arg) {
                const char *sep = strchr(arg, '|');
                if (!sep) sep = strchr(arg, '=');
                if (sep) {
                    char old_n[64] = "", new_n[64] = "";
                    size_t olen = (size_t)(sep - arg);
                    if (olen >= sizeof(old_n)) olen = sizeof(old_n) - 1u;
                    memcpy(old_n, arg, olen);
                    old_n[olen] = '\0';
                    rosie_strlcpy(new_n, sep + 1, sizeof(new_n));
                    rosie_str_trim_inplace(old_n);
                    rosie_str_trim_inplace(new_n);
                    if (old_n[0] && new_n[0]) {
                        vox_meeting_rename_speaker(h->meeting, old_n, new_n);
                    }
                }
            } else if (g_ascii_strcasecmp(cmd, "rpc-transcribe") == 0 ||
                       g_ascii_strcasecmp(cmd, "rpc-vault-ask") == 0 ||
                       g_ascii_strcasecmp(cmd, "rpc-vault-resum") == 0) {
                vox_meeting_handle_rpc(h->meeting, cmd, arg);
            }
        }
    } else if (g_strcmp0(name, "agent.cmd") == 0 && h->agent && h->agent_hud) {
        g_autofree char *cmd = vox_read_trimmed(h->paths.agent_cmd);
        g_unlink(h->paths.agent_cmd);
        if (cmd && *cmd) {
            char *sp = strchr(cmd, ' ');
            const char *arg = NULL;
            if (sp) {
                *sp = '\0';
                arg = sp + 1;
                while (*arg == ' ') arg++;
                if (!*arg) arg = NULL;
            }
            if (g_ascii_strcasecmp(cmd, "hub") == 0 || g_ascii_strcasecmp(cmd, "toggle") == 0) {
                vox_agent_hud_toggle_hub(h->agent_hud);
            } else if (g_ascii_strcasecmp(cmd, "run") == 0 && arg) {
                rosie_linux_agent_start(h->agent, arg);
            } else if (g_ascii_strcasecmp(cmd, "plan") == 0 && arg) {
                rosie_linux_agent_start_managed(h->agent, arg, true, false);
            } else if (g_ascii_strcasecmp(cmd, "plan-step") == 0 && arg) {
                rosie_linux_agent_start_managed(h->agent, arg, true, true);
            } else if (g_ascii_strcasecmp(cmd, "resume-queue") == 0) {
                rosie_linux_agent_resume_queue(h->agent);
            } else if (g_ascii_strcasecmp(cmd, "skip") == 0) {
                rosie_linux_agent_skip_phase(h->agent);
            } else if (g_ascii_strcasecmp(cmd, "retry") == 0) {
                rosie_linux_agent_retry_phase(h->agent);
            } else if (g_ascii_strcasecmp(cmd, "add") == 0 && arg) {
                rosie_linux_agent_add_subtask(h->agent, NULL, arg);
            } else if (g_ascii_strcasecmp(cmd, "next") == 0) {
                rosie_linux_agent_approve(h->agent);
            } else if (g_ascii_strcasecmp(cmd, "skill-save") == 0) {
                rosie_linux_agent_skill_save(h->agent, arg);
            } else if (g_ascii_strcasecmp(cmd, "skill-refine") == 0) {
                rosie_linux_agent_skill_refine(h->agent, arg);
            } else if (g_ascii_strcasecmp(cmd, "workflow-run") == 0 && arg) {
                rosie_linux_agent_run_workflow(h->agent, arg, false, false);
            } else if (g_ascii_strcasecmp(cmd, "workflow-dry-run") == 0 && arg) {
                rosie_linux_agent_run_workflow(h->agent, arg, true, false);
            } else if (g_ascii_strcasecmp(cmd, "workflow-sched") == 0 && arg) {
                rosie_linux_agent_run_workflow(h->agent, arg, false, true);
            } else if (g_ascii_strcasecmp(cmd, "workflow-resume") == 0 && arg) {
                rosie_linux_agent_resume_workflow(h->agent, arg);
            } else if (g_ascii_strcasecmp(cmd, "workflow-stop") == 0) {
                (void)rosie_linux_agent_stop_workflow(h->agent, arg);
            } else if (g_ascii_strcasecmp(cmd, "workflow-pick-web") == 0) {
                const char *rt = g_get_user_runtime_dir();
                g_autofree char *outp = g_build_filename(rt ? rt : "/tmp", "rosie", "workflow_pick.yaml", NULL);
                rosie_linux_agent_pick_web_anchor(h->agent, arg, outp);
            } else if (g_ascii_strcasecmp(cmd, "workflow-pick-native") == 0) {
                const char *rt = g_get_user_runtime_dir();
                g_autofree char *outp = g_build_filename(rt ? rt : "/tmp", "rosie", "workflow_pick.yaml", NULL);
                rosie_linux_agent_pick_native_anchor(h->agent, arg, outp);
            } else if (g_ascii_strcasecmp(cmd, "reply") == 0 && arg) {
                rosie_linux_agent_reply(h->agent, arg);
            } else if (g_ascii_strcasecmp(cmd, "steer") == 0 && arg) {
                rosie_linux_agent_steer(h->agent, arg);
            } else if (g_ascii_strcasecmp(cmd, "chat-start") == 0) {
                if (h->tts) rosie_tts_prewarm_async(h->tts, &h->cfg);
                rosie_linux_agent_chat_start(h->agent, h->active_lang ? h->active_lang : h->cfg.primary_language);
                if (arg && *arg) {
                    hud_spawn_chat_or_look_ex(h, false, true, arg);
                } else {
                    const char *greet = (h->active_lang && g_ascii_strncasecmp(h->active_lang, "tr", 2) == 0)
                                      ? "Dinliyorum, ne konuşalım?"
                                      : "I'm listening, what's up?";
                    rosie_linux_agent_chat_record_greeting(h->agent, greet);
                    if (!hud_tts_policy_speak(h, greet, "auto", on_tts_ask_done, h, NULL)) {
                        rosie_linux_agent_chat_set_phase(h->agent, ROSIE_CHAT_PHASE_LISTENING);
                        hud_begin_handsfree_listen(h);
                    }
                }
            } else if (g_ascii_strcasecmp(cmd, "chat") == 0 && arg) {
                /* Plain "chat <text>" ONLY continues an already-active chat session — explicit
                 * chat entry always goes through "chat-start" so stale files never hijack dictation! */
                if (rosie_linux_agent_is_chatting(h->agent)) {
                    hud_spawn_chat_or_look_ex(h, false, true, arg);
                }
            } else if (g_ascii_strcasecmp(cmd, "chat-input") == 0) {
                if (h->tts) rosie_tts_prewarm_async(h->tts, &h->cfg);
                if (!rosie_linux_agent_is_chatting(h->agent)) {
                    rosie_linux_agent_chat_start(h->agent, h->active_lang ? h->active_lang : h->cfg.primary_language);
                }
                if (h->chat_hud) rosie_chat_hud_toggle_input(h->chat_hud);
            } else if (g_ascii_strcasecmp(cmd, "chat-end") == 0) {
                hud_cancel_active_chat(h, false);
                if (h->asr_state == VOX_ASR_RECORDING || h->asr_state == VOX_ASR_TRANSCRIBING ||
                    h->mode == VOX_MODE_RECORDING || h->mode == VOX_MODE_TRANSCRIBING) {
                    h->auto_stop_active = false;
                    h->auto_stop_fired  = true;
                    g_unlink(h->paths.wake_session);
                    vox_asr_backend()->cancel_recording();
                }
            } else if (g_ascii_strcasecmp(cmd, "look-cursor") == 0) {
                hud_spawn_chat_or_look(h, true, arg ? arg : "");
            } else if (g_ascii_strcasecmp(cmd, "look-screen") == 0) {
                hud_spawn_chat_or_look(h, true, (arg && *arg) ? arg : "What is on my screen right now?");
            } else if (g_ascii_strcasecmp(cmd, "incognito-toggle") == 0 ||
                       g_ascii_strcasecmp(cmd, "incognito-on") == 0 ||
                       g_ascii_strcasecmp(cmd, "incognito-off") == 0) {
                bool on = (g_ascii_strcasecmp(cmd, "incognito-on") == 0)
                        ? true
                        : ((g_ascii_strcasecmp(cmd, "incognito-off") == 0)
                               ? false
                               : !rosie_linux_agent_is_incognito(h->agent));
                bool persist = !(arg && g_ascii_strcasecmp(arg, "ephemeral") == 0);
                rosie_linux_agent_set_incognito(h->agent, on);
                if (persist && h->config_path) {
                    g_mutex_lock(&h->cfg_mu);
                    h->cfg.privacy_incognito = on;
                    g_mutex_unlock(&h->cfg_mu);
                    (void)rosie_config_write_key(h->config_path, "privacy", "incognito",
                                                 on ? "true" : "false");
                    int64_t new_mt = vox_file_mtime_us(h->config_path);
                    if (new_mt > 0) h->config_mtime = new_mt;
                }
                hud_show_warning(h, "Rosie", on ? "Incognito mode ON" : "Incognito mode OFF");
            } else if (g_ascii_strcasecmp(cmd, "panic-lock") == 0) {
                rosie_linux_agent_panic_lock(h->agent);
                hud_cancel_active_chat(h, false);
                hud_show_warning(h, "Rosie", "Panic Lock engaged");
            } else if (g_ascii_strcasecmp(cmd, "unlock-clear") == 0) {
                rosie_linux_agent_unlock_clear(h->agent);
                hud_show_warning(h, "Rosie", "Rosie unlocked");
            } else if (g_ascii_strcasecmp(cmd, "workflows-list") == 0) {
                char wlist[512] = "";
                (void)rosie_linux_agent_list_workflows(h->agent, wlist, sizeof(wlist));
                hud_show_warning(h, "Workflows",
                                 wlist[0] ? wlist : "No saved workflows yet.");
            } else if (g_ascii_strcasecmp(cmd, "approve") == 0) {
                rosie_linux_agent_approve(h->agent);
            } else if (g_ascii_strcasecmp(cmd, "deny") == 0) {
                rosie_linux_agent_deny(h->agent);
            } else if (g_ascii_strcasecmp(cmd, "pause") == 0) {
                rosie_linux_agent_pause(h->agent);
            } else if (g_ascii_strcasecmp(cmd, "resume") == 0) {
                rosie_linux_agent_resume(h->agent);
            } else if (g_ascii_strcasecmp(cmd, "stop") == 0 || g_ascii_strcasecmp(cmd, "cancel") == 0) {
                hud_cancel_active_chat(h, true);
                if (h->asr_state == VOX_ASR_RECORDING || h->asr_state == VOX_ASR_TRANSCRIBING ||
                    h->mode == VOX_MODE_RECORDING || h->mode == VOX_MODE_TRANSCRIBING) {
                    h->auto_stop_active = false;
                    h->auto_stop_fired  = true;
                    g_unlink(h->paths.wake_session);
                    hud_scrub_and_unlink_file(h->paths.edit_selection);
                    vox_asr_backend()->cancel_recording();
                }
                vox_compositor_reset_submap();
            }
        }
    } else if (g_strcmp0(name, "audio.sock") == 0 && !h->audio_chan && !h->asr_daemon) {
        hud_schedule_audio_reconnect(h);
    }
}

/* Shared waveform & noise-gate audio level updater (used by both builtin ASR and audio.sock). */
static void hud_push_audio_sample(HudApp *h, float lo, float hi, float db) {
    double gate_db = h->cfg.audio_noise_gate_db;
    double ceil_db = fmax(gate_db + 6.0, h->cfg.audio_ceiling_db);
    double gain    = h->cfg.audio_gain;

    /* Hard noise gate: room/fan noise below gate_db stays cleanly flat at 0.0. */
    double level = 0.0;
    if ((double)db > gate_db) {
        double db_norm  = CLAMP(((double)db - gate_db) / (ceil_db - gate_db), 0.0, 1.0);
        double gate_amp = pow(10.0, gate_db / 20.0);
        double amp      = fmax(fabs((double)lo), fabs((double)hi));
        double amp_norm = (amp > gate_amp)
            ? CLAMP(pow((amp - gate_amp) * 3.8 * gain, 0.72), 0.0, 1.0)
            : 0.0;
        level = CLAMP(fmax(db_norm * gain, amp_norm * 0.85), 0.0, 1.0);
    }

    memmove(&h->raw_levels[0], &h->raw_levels[1], (NUM_BARS - 1) * sizeof(double));
    h->raw_levels[NUM_BARS - 1] = level;
    h->current_db = (double)db;
    if (h->chat_hud && rosie_chat_hud_is_visible(h->chat_hud)) {
        rosie_chat_hud_set_audio_level(h->chat_hud, level);
    }
    /* Drive hands-free auto-stop on silence directly from the mic stream unconditionally
     * whenever recording — even if both the dictation pill and Chat HUD are hidden!
     * Prevents invisible stuck recordings if an overlay closes mid-listen. */
    if (h->mode == VOX_MODE_RECORDING && h->auto_stop_active && !h->auto_stop_fired && !h->preview_mode) {
        int64_t now = g_get_monotonic_time();
        if ((double)db > gate_db) {
            h->auto_stop_heard_speech   = true;
            h->auto_stop_last_speech_us = now;
        } else if (h->auto_stop_heard_speech &&
                   (now - h->auto_stop_last_speech_us) >= (int64_t)h->cfg.auto_stop_silence_ms * 1000LL) {
            h->auto_stop_fired = true;
            vox_asr_backend()->stop_recording();
        } else if (!h->auto_stop_heard_speech &&
                   (now - h->record_started_us) >= (int64_t)h->cfg.auto_stop_max_wait_ms * 1000LL) {
            h->auto_stop_fired = true;
            g_unlink(h->paths.wake_session);
            vox_asr_backend()->cancel_recording();
        }
    }
}

static void on_asr_audio_done_learn_owner(const float *pcm, size_t n_samples, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return;
    if (pcm && n_samples > 0u) {
        /* C-06: Cache a bounded copy of the latest voice turn PCM, RMS, and echo-bleed state
         * so `hud_spawn_chat_or_look_ex()` passes live biometric audio into `rosie_linux_agent_chat_turn_ex()`. */
        size_t cap_n = n_samples;
        const size_t max_n = 16000u * 15u; /* 15 s @ 16 kHz cap */
        if (cap_n > max_n) cap_n = max_n;
        double sum_sq = 0.0;
        for (size_t i = 0; i < cap_n; i++) {
            double v = (double)pcm[i];
            sum_sq += v * v;
        }
        float rms = (float)sqrt(sum_sq / (double)cap_n);
        bool echo_bleed = (h->tts != NULL && rosie_tts_in_echo_guard(h->tts, 600));
        float *copy = (float *)malloc(cap_n * sizeof(float));
        if (copy) {
            memcpy(copy, pcm, cap_n * sizeof(float));
            g_mutex_lock(&h->voice_turn_mu);
            if (h->last_voice_pcm) {
                rosie_secure_zero(h->last_voice_pcm, h->last_voice_n_pcm * sizeof(float));
                free(h->last_voice_pcm);
            }
            h->last_voice_pcm        = copy;
            h->last_voice_n_pcm      = cap_n;
            h->last_voice_rms        = rms;
            h->last_voice_echo_bleed = echo_bleed;
            h->last_voice_ts_us      = g_get_monotonic_time();
            g_mutex_unlock(&h->voice_turn_mu);
        }
    }
    /* C-07: Only learn/adapt owner voiceprint on >= 2s clips when neither incognito nor Auto-Hush! */
    if (h->meeting && pcm && n_samples >= 32000u) {
        bool incog = (h->agent && rosie_linux_agent_is_incognito(h->agent));
        bool sens  = false;
        if (!incog && h->cfg.privacy_auto_hush) {
            VoxWindowContext wctx = {0};
            vox_compositor_query_active(&wctx);
            sens = rosie_privacy_is_sensitive_window(wctx.app_class, wctx.title, NULL, 0u);
            vox_compositor_clear(&wctx);
        }
        if (!incog && !sens) {
            vox_meeting_learn_owner_voice_async(h->meeting, pcm, n_samples);
        }
    }
}

static void on_builtin_audio_level(float lo, float hi, float db, void *userdata) {
    hud_push_audio_sample((HudApp *)userdata, lo, hi, db);
}

/* Non-blocking audio.sock reader: parses 16-byte `<Ifff` (seq, min, max, dB) frames. */
static void hud_close_audio_socket(HudApp *h) {
    if (h->audio_watch_id) {
        g_source_remove(h->audio_watch_id);
        h->audio_watch_id = 0;
    }
    if (h->audio_chan) {
        g_io_channel_shutdown(h->audio_chan, FALSE, NULL);
        g_io_channel_unref(h->audio_chan);
        h->audio_chan = NULL;
    }
    h->sock_buf_len = 0;
}

static gboolean on_audio_sock_event(GIOChannel *src, GIOCondition cond, gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    if (cond & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)) {
        hud_close_audio_socket(h);
        hud_schedule_audio_reconnect(h);
        return G_SOURCE_REMOVE;
    }

    int fd = g_io_channel_unix_get_fd(src);
    for (;;) {
        uint8_t tmp[512];
        ssize_t n = read(fd, tmp, sizeof(tmp));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            hud_close_audio_socket(h);
            hud_schedule_audio_reconnect(h);
            return G_SOURCE_REMOVE;
        }
        if (n == 0) {
            hud_close_audio_socket(h);
            hud_schedule_audio_reconnect(h);
            return G_SOURCE_REMOVE;
        }
        for (ssize_t i = 0; i < n; i++) {
            h->sock_buf[h->sock_buf_len++] = tmp[i];
            if (h->sock_buf_len == 16) {
                float lo = 0.0f, hi = 0.0f, db = -90.0f;
                memcpy(&lo, h->sock_buf + 4, 4);
                memcpy(&hi, h->sock_buf + 8, 4);
                memcpy(&db, h->sock_buf + 12, 4);
                h->sock_buf_len = 0;
                hud_push_audio_sample(h, lo, hi, db);
            }
        }
    }
    return G_SOURCE_CONTINUE;
}

static gboolean try_connect_audio_sock(gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    h->audio_reconnect_id = 0;
    if (h->audio_chan || h->preview_mode) return G_SOURCE_REMOVE;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return G_SOURCE_REMOVE;

    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    g_strlcpy(addr.sun_path, h->paths.audio_sock, sizeof(addr.sun_path));

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 && errno != EINPROGRESS) {
        close(fd);
        /* Retry quietly every 3s only while socket is unavailable. */
        h->audio_reconnect_id = g_timeout_add_seconds(3, try_connect_audio_sock, h);
        return G_SOURCE_REMOVE;
    }

    h->audio_chan = g_io_channel_unix_new(fd);
    g_io_channel_set_close_on_unref(h->audio_chan, TRUE);
    g_io_channel_set_encoding(h->audio_chan, NULL, NULL);
    g_io_channel_set_buffered(h->audio_chan, FALSE);
    h->audio_watch_id = g_io_add_watch(
        h->audio_chan, G_IO_IN | G_IO_HUP | G_IO_ERR, on_audio_sock_event, h
    );
    return G_SOURCE_REMOVE;
}

static void hud_schedule_audio_reconnect(HudApp *h) {
    if (h->audio_reconnect_id || h->preview_mode) return;
    h->audio_reconnect_id = g_timeout_add_seconds(2, try_connect_audio_sock, h);
}

/* Compositor VSync frame tick — locks cleanly to the monitor refresh rate (60–240 Hz)
 * and detaches completely when hidden so idle CPU stays literally 0.00%!
 */
static gboolean on_frame_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer userdata) {
    (void)widget;
    HudApp *h = (HudApp *)userdata;

    gint64 frame_us = clock ? gdk_frame_clock_get_frame_time(clock) : g_get_monotonic_time();
    double dt = 0.016;
    if (h->last_frame_us > 0 && frame_us > h->last_frame_us) {
        dt = CLAMP((double)(frame_us - h->last_frame_us) / 1e6, 0.001, 0.05);
    }
    h->last_frame_us = frame_us;
    h->anim_time += dt;
    int64_t now = g_get_monotonic_time();
    hud_sync_agent_live_flags(h);

    if ((h->mode == VOX_MODE_DONE || h->mode == VOX_MODE_WARNING || h->mode == VOX_MODE_LANG_SWITCH) &&
        h->auto_hide_secs > 0.0) {
        if ((double)(now - h->mode_started_us) / 1e6 >= h->auto_hide_secs) {
            h->target_opacity = 0.0;
        }
    }

    double op = vox_spring_step(&h->opacity_spring, h->target_opacity, dt);
    double clamped = CLAMP(op, 0.0, 1.0);
    double enter_target = (h->target_opacity > 0.5) ? 1.0 : 0.0;
    double enter = CLAMP(vox_spring_step(&h->enter_spring, enter_target, dt), 0.0, 1.0);
    if (fabs(enter_target - enter) < 0.003 && fabs(h->enter_spring.velocity) < 0.05) {
        vox_spring_reset(&h->enter_spring, enter_target);
        enter = enter_target;
    }

    if (h->target_opacity == 0.0 && clamped <= 0.015 && fabs(h->opacity_spring.velocity) < 0.2) {
        vox_spring_reset(&h->opacity_spring, 0.0);
        vox_spring_reset(&h->enter_spring,   0.0);
        gtk_widget_set_opacity(h->win, 0.0);
        gtk_widget_set_visible(h->win, FALSE);
        vox_caption_clear(h->caption);
        h->mode = VOX_MODE_HIDDEN;
        h->tick_id = 0;
        h->last_frame_us = 0;
        return G_SOURCE_REMOVE;
    }

    /* Smoothly glide ONLY the pill out from the screen edge while the glow stays welded to y=height! */
    int target_m = (int)lrint((double)h->cfg.edge_margin_px - 20.0 * (1.0 - enter));
    hud_apply_edge_margin(h, MAX(4, target_m));

    vox_caption_step(h->caption, dt);
    gtk_widget_set_opacity(h->win, h->capture_veiled ? 0.0 : clamped);

    /* Dynamic spring pill width morphing: breathes wider when speaking loudly and glides
     * smoothly into a sleek compact capsule when transcribing/polishing or paused!
     */
    if (h->mode == VOX_MODE_WARNING) {
        if (h->last_pill_req_w != -1) {
            h->last_pill_req_w = -1;
            gtk_widget_set_size_request(h->shell, -1, -1);
        }
    } else {
        double target_pw = 282.0;
        if (h->mode == VOX_MODE_RECORDING) {
            double base_w = h->edit_mode ? 324.0 : 282.0;
            target_pw = base_w + 26.0 * CLAMP(h->vol_spring.value, 0.0, 1.0);
        } else if (h->mode == VOX_MODE_TRANSCRIBING) {
            /* Generous full-width pill so the flowing ribbon + centered scrim label breathe cleanly. */
            target_pw = 286.0;
        } else if (h->mode == VOX_MODE_PAUSED) {
            target_pw = 288.0;
        } else if (h->mode == VOX_MODE_LANG_SWITCH) {
            target_pw = 196.0;
        }
        double pw = vox_spring_step(&h->pill_w_spring, target_pw, dt);
        /* Snap to EVEN integer widths so the centered pill expands symmetrically (0px center wobble!). */
        int req_w = ((int)lrint(CLAMP(pw, 210.0, 420.0)) + 1) & ~1;
        if (req_w != h->last_pill_req_w) {
            h->last_pill_req_w = req_w;
            gtk_widget_set_size_request(h->shell, req_w, -1);
        }
    }

    gtk_widget_queue_draw(h->glow_area);

    if (h->mode == VOX_MODE_RECORDING) {
        double seg = fmax(0.0, (double)(now - h->record_started_us) / 1e6);
        int total_sec = (int)(h->accumulated_secs + seg);
        /* Only touch GtkLabel once per second instead of every VSync frame. */
        if (total_sec != h->last_timer_sec) {
            h->last_timer_sec = total_sec;
            char tbuf[16];
            snprintf(tbuf, sizeof(tbuf), "%d:%02d", total_sec / 60, total_sec % 60);
            gtk_label_set_text(GTK_LABEL(h->timer_label), tbuf);

            if (!h->preview_mode) {
                double rem = (double)h->max_duration_secs - seg;
                if (rem > 0.0 && rem <= 15.0) {
                    char wbuf[64];
                    snprintf(wbuf, sizeof(wbuf), "Recording limit in %ds", (int)ceil(rem));
                    gtk_widget_add_css_class(h->timer_label, "warn-near");
                    gtk_label_set_text(GTK_LABEL(h->warn_label), wbuf);
                    gtk_widget_set_visible(h->warn_label, TRUE);
                } else if (rem <= 0.0) {
                    gtk_widget_add_css_class(h->timer_label, "warn-near");
                    gtk_label_set_text(GTK_LABEL(h->warn_label), "Recording limit reached — transcribing");
                    gtk_widget_set_visible(h->warn_label, TRUE);
                }
            }
        }
        if (h->preview_mode) {
            double synth = 0.42 + 0.38 * sin(h->anim_time * 5.2) * cos(h->anim_time * 2.1);
            memmove(&h->raw_levels[0], &h->raw_levels[1], (NUM_BARS - 1) * sizeof(double));
            h->raw_levels[NUM_BARS - 1] = CLAMP(fabs(synth), 0.10, 0.96);
            h->current_db = -42.0 + 30.0 * h->raw_levels[NUM_BARS - 1];
        }

        for (size_t i = 0; i < NUM_BARS; i++) {
            double pos = ((double)i / (double)(NUM_BARS - 1)) * 2.0 - 1.0;
            double env = 0.58 + 0.42 * cos(pos * G_PI * 0.48);
            double target = CLAMP(fmax(0.08, h->raw_levels[i] * env), 0.08, 1.0);
            double v = vox_spring_step(&h->bar_springs[i], target, dt);
            h->bar_springs[i].value = CLAMP(v, 0.06, 1.05);
        }

        double gate_db = h->cfg.audio_noise_gate_db;
        double ceil_db = fmax(gate_db + 6.0, h->cfg.audio_ceiling_db);
        double vt = (h->current_db > gate_db)
            ? CLAMP(((h->current_db - gate_db) / (ceil_db - gate_db)) * h->cfg.audio_gain, 0.0, 1.0)
            : 0.0;
        double v = CLAMP(vox_spring_step(&h->vol_spring, vt, dt), 0.0, 1.0);
        h->vol_spring.value = v;

        /* Configurable hands-free auto-stop on silence (for wake-word and optional toggle sessions). */
        if (h->auto_stop_active && !h->auto_stop_fired && !h->preview_mode) {
            if (h->current_db > gate_db) {
                h->auto_stop_heard_speech   = true;
                h->auto_stop_last_speech_us = now;
            } else if (h->auto_stop_heard_speech &&
                       (now - h->auto_stop_last_speech_us) >= (int64_t)h->cfg.auto_stop_silence_ms * 1000LL) {
                h->auto_stop_fired = true;
                vox_asr_backend()->stop_recording();
            } else if (!h->auto_stop_heard_speech &&
                       (now - h->record_started_us) >= (int64_t)h->cfg.auto_stop_max_wait_ms * 1000LL) {
                h->auto_stop_fired = true;
                g_unlink(h->paths.wake_session);
                vox_asr_backend()->cancel_recording();
            }
        }

        gtk_widget_queue_draw(h->wave_area);

    } else if (h->mode == VOX_MODE_TRANSCRIBING) {
        gtk_widget_queue_draw(h->wave_area);
    } else if (h->mode == VOX_MODE_LANG_SWITCH) {
        vox_spring_step(&h->lang_spring, 1.0, dt);
        gtk_widget_queue_draw(h->lang_area);
    } else if (h->mode == VOX_MODE_DONE || h->mode == VOX_MODE_WARNING) {
        gtk_widget_queue_draw(h->progress_area);
    }

    /* Advance Playful Soul v2 Wild Rose Aperture at native VSync when Mascot HUD debug mode is active! */
    if (hud_mascot_active(h) && h->mode != VOX_MODE_HIDDEN && h->mode != VOX_MODE_LANG_SWITCH) {
        RosieMascotInput minp;
        memset(&minp, 0, sizeof(minp));
        minp.personality = (h->cfg.debug_mascot_hud == ROSIE_MASCOT_HUD_CALM)
            ? ROSIE_PERSONALITY_CALM : ROSIE_PERSONALITY_PLAYFUL;

        if (h->mode == VOX_MODE_RECORDING) {
            minp.state = h->edit_mode ? ROSIE_MASCOT_EDITING : ROSIE_MASCOT_LISTENING;
            RosieMascotAudioFrame af;
            bool got_live = (!h->preview_mode && h->asr_daemon &&
                             vox_asr_backend()->daemon_get_mascot_audio &&
                             vox_asr_backend()->daemon_get_mascot_audio(h->asr_daemon, &af));
            if (got_live) {
                /* Respect configured noise gate so room hum never falsely wakes the petals! */
                double gate_db = h->cfg.audio_noise_gate_db;
                double gate_mul = (h->current_db > gate_db) ? 1.0 : 0.0;
                minp.voice_level      = af.voice_level      * gate_mul;
                minp.voice_peak       = af.voice_peak       * gate_mul;
                minp.voice_brightness = af.voice_brightness * gate_mul;
                for (int b = 0; b < ROSIE_ROSE_PETALS; b++) {
                    minp.band_energy[b] = af.band_energy[b] * gate_mul;
                }
            } else {
                double vl = CLAMP(h->vol_spring.value, 0.0, 1.0);
                minp.voice_level      = vl;
                minp.voice_peak       = CLAMP(h->raw_levels[NUM_BARS - 1], 0.0, 1.0);
                minp.voice_brightness = 0.45 + 0.30 * sin(h->anim_time * 3.7);
                for (int b = 0; b < ROSIE_ROSE_PETALS; b++) {
                    size_t bi = (size_t)((b + 1) * (NUM_BARS / (ROSIE_ROSE_PETALS + 1)));
                    minp.band_energy[b] = CLAMP(h->raw_levels[bi] * 0.75 + vl * 0.35, 0.0, 1.0);
                }
            }
        } else if (h->mode == VOX_MODE_TRANSCRIBING) {
            minp.state = ROSIE_MASCOT_POLISHING;
        } else if (h->mode == VOX_MODE_PAUSED) {
            minp.state = ROSIE_MASCOT_PAUSED;
        } else if (h->mode == VOX_MODE_DONE) {
            minp.state = h->mascot_cancel_flash ? ROSIE_MASCOT_CANCELLED : ROSIE_MASCOT_SENT;
        } else if (h->mode == VOX_MODE_WARNING) {
            minp.state = ROSIE_MASCOT_ALERT;
        } else {
            minp.state = ROSIE_MASCOT_IDLE;
        }
        rosie_mascot_step(&h->mascot, &minp, dt, &h->mascot_pose);
    }

    return G_SOURCE_CONTINUE;
}

static void hud_ensure_ticking(HudApp *h) {
    if (!h->tick_id && h->win) {
        h->last_frame_us = 0;
        h->tick_id = gtk_widget_add_tick_callback(h->win, on_frame_tick, h, NULL);
    }
}

static void hud_stop_ticking(HudApp *h) {
    if (h->tick_id && h->win) {
        gtk_widget_remove_tick_callback(h->win, h->tick_id);
        h->tick_id = 0;
        h->last_frame_us = 0;
    }
}

#define GLOW_TEX_W 320
#define GLOW_TEX_H 80

/* Native GPU Vulkan texture widget: renders portable pure-C17 glow (`core/rosie_glow.c`,
 * shared with Windows Direct2D & macOS Metal!) into a tiny 320x80 BGRA buffer (~0.15 ms),
 * upscales smoothly via GPU bilinear filtering (`GSK_SCALING_FILTER_LINEAR`) with ZERO push_mask
 * FBOs (100% preserving Hyprland frosted blur!), and draws 144 Hz captions completely unclipped!
 */
struct _RosieGlowCanvas {
    GtkWidget  parent_instance;
    HudApp    *hud;
};

#define ROSIE_TYPE_GLOW_CANVAS (rosie_glow_canvas_get_type())
G_DECLARE_FINAL_TYPE(RosieGlowCanvas, rosie_glow_canvas, ROSIE, GLOW_CANVAS, GtkWidget)
G_DEFINE_TYPE(RosieGlowCanvas, rosie_glow_canvas, GTK_TYPE_WIDGET)

static RosieGlowMode to_glow_mode(VoxDisplayMode m) {
    switch (m) {
        case VOX_MODE_RECORDING:    return ROSIE_GLOW_RECORDING;
        case VOX_MODE_PAUSED:       return ROSIE_GLOW_PAUSED;
        case VOX_MODE_TRANSCRIBING: return ROSIE_GLOW_TRANSCRIBING;
        case VOX_MODE_DONE:         return ROSIE_GLOW_DONE;
        case VOX_MODE_WARNING:      return ROSIE_GLOW_WARNING;
        case VOX_MODE_LANG_SWITCH:  return ROSIE_GLOW_LANG_SWITCH;
        case VOX_MODE_HIDDEN:
        default:                    return ROSIE_GLOW_HIDDEN;
    }
}

static void rosie_glow_canvas_snapshot(GtkWidget *widget, GtkSnapshot *snap) {
    RosieGlowCanvas *self = ROSIE_GLOW_CANVAS(widget);
    HudApp *h = self->hud;
    if (!h || h->mode == VOX_MODE_HIDDEN) return;

    int w    = gtk_widget_get_width(widget);
    int h_px = gtk_widget_get_height(widget);
    if (w <= 4 || h_px <= 4) return;

    bool mascot_mode = hud_mascot_active(h) && h->mode != VOX_MODE_LANG_SWITCH;
    double enter = CLAMP(h->enter_spring.value, 0.0, 1.0);
    double pw = (double)gtk_widget_get_width(h->shell);
    double ph = (double)gtk_widget_get_height(h->shell);
    if (pw < 10.0) pw = 420.0;
    if (ph < 10.0) ph = 52.0;

    double cx = (double)w * 0.5;
    double cy = (double)h_px * 0.5;
    double pill_left  = cx - pw * 0.5;
    double pill_right = cx + pw * 0.5;
    double pill_top   = cy - ph * 0.5;
    double pill_bot   = cy + ph * 0.5;

    if (mascot_mode) {
        /* Pill-less floating Wild Rose anchor: glides smoothly out from screen bezel with ZERO box! */
        VoxPosition pos = h->cfg.position;
        double em = (double)h->cfg.edge_margin_px;
        double sm = (double)h->cfg.side_margin_px;
        pw = 240.0;
        ph = 56.0;
        if (pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_TOP_LEFT) {
            cx = sm + 42.0;
        } else if (pos == VOX_POS_BOTTOM_RIGHT || pos == VOX_POS_TOP_RIGHT) {
            cx = (double)w - sm - 42.0;
        } else {
            cx = (double)w * 0.5;
        }
        if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
            cy = (double)h_px - em - 30.0 + 22.0 * (1.0 - enter);
        } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
            cy = em + 30.0 - 22.0 * (1.0 - enter);
        } else {
            cy = (double)h_px * 0.5;
        }
        pill_left  = cx - 120.0;
        pill_right = cx + 120.0;
        pill_top   = cy - 36.0;
        pill_bot   = cy + 36.0;
    } else {
        graphene_rect_t bounds;
        if (gtk_widget_compute_bounds(h->shell, widget, &bounds) && bounds.size.width > 1.0f) {
            pill_left  = (double)bounds.origin.x;
            pill_right = (double)bounds.origin.x + (double)bounds.size.width;
            cx         = pill_left + (double)bounds.size.width * 0.5;
            cy         = (double)bounds.origin.y + (double)bounds.size.height * 0.5;
            pw         = (double)bounds.size.width;
            ph         = (double)bounds.size.height;
            pill_top   = (double)bounds.origin.y;
            pill_bot   = (double)bounds.origin.y + ph;
        }
    }

    /* 1. Render portable C17 glow buffer -> GPU Vulkan bilinear upscale (zero push_mask FBO!). */
    if (!h->glow_rgba) {
        h->glow_rgba = g_new0(uint8_t, (size_t)GLOW_TEX_W * (size_t)GLOW_TEX_H * 4U);
    }
    VoxRgb pal[3];
    vox_render_resolve_palette_for_lang(&h->cfg, &h->theme, h->active_lang, pal);
    /* C-06: Reflect M64–M67 privacy/liveness halo state directly in the HUD bezel glow. */
    g_mutex_lock(&h->policy_mu);
    RosiePrivacyHalo active_halo = h->policy_halo;
    g_mutex_unlock(&h->policy_mu);
    if (active_halo == ROSIE_HALO_INCOGNITO) {
        pal[0] = (VoxRgb){ 0.48, 0.36, 0.78 };
        pal[1] = (VoxRgb){ 0.35, 0.42, 0.72 };
        pal[2] = (VoxRgb){ 0.62, 0.44, 0.86 };
    } else if (active_halo == ROSIE_HALO_LOCKED) {
        pal[0] = (VoxRgb){ 0.92, 0.24, 0.28 };
        pal[1] = (VoxRgb){ 0.78, 0.18, 0.22 };
        pal[2] = (VoxRgb){ 0.98, 0.42, 0.30 };
    } else if (active_halo == ROSIE_HALO_APPROVAL) {
        pal[0] = (VoxRgb){ 0.96, 0.68, 0.18 };
        pal[1] = (VoxRgb){ 0.90, 0.52, 0.14 };
        pal[2] = (VoxRgb){ 1.00, 0.80, 0.32 };
    } else if (active_halo == ROSIE_HALO_TRUSTED) {
        pal[0] = (VoxRgb){ 0.22, 0.76, 0.68 };
        pal[1] = (VoxRgb){ 0.18, 0.62, 0.72 };
        pal[2] = (VoxRgb){ 0.36, 0.86, 0.74 };
    }

    RosieGlowParams gp = {
        .surf_w         = (double)w,
        .surf_h         = (double)h_px,
        .pill_w         = pw,
        .pill_h         = ph,
        .pill_cx        = cx,
        .pill_cy        = cy,
        .position       = h->cfg.position,
        .mode           = to_glow_mode(h->mode),
        .palette        = {
            { pal[0].r, pal[0].g, pal[0].b },
            { pal[1].r, pal[1].g, pal[1].b },
            { pal[2].r, pal[2].g, pal[2].b },
        },
        .glow_intensity = h->cfg.glow_intensity,
        .enter_progress = enter,
        .voice_level    = h->vol_spring.value,
        .anim_time      = h->anim_time,
        .edit_mode      = h->edit_mode,
    };
    rosie_glow_render_bgra(h->glow_rgba, GLOW_TEX_W, GLOW_TEX_H, &gp);

    GBytes *bytes = g_bytes_new_static(h->glow_rgba, (size_t)GLOW_TEX_W * (size_t)GLOW_TEX_H * 4U);
    GdkTexture *tex = gdk_memory_texture_new(
        GLOW_TEX_W, GLOW_TEX_H,
        GDK_MEMORY_B8G8R8A8_PREMULTIPLIED,
        bytes,
        (size_t)GLOW_TEX_W * 4U
    );
    g_bytes_unref(bytes);

    graphene_rect_t full = GRAPHENE_RECT_INIT(0.0f, 0.0f, (float)w, (float)h_px);
    gtk_snapshot_append_scaled_texture(snap, tex, GSK_SCALING_FILTER_LINEAR, &full);
    g_object_unref(tex);

    /* 2. Draw floating Wild Rose Aperture (when Mascot HUD debug mode is active) + 144 Hz captions! */
    bool has_cap = vox_caption_has_text(h->caption);
    bool has_mwarn = (mascot_mode && h->mode == VOX_MODE_WARNING && h->mascot_warn_text && *h->mascot_warn_text);
    if (mascot_mode || has_cap) {
        cairo_t *cr = gtk_snapshot_append_cairo(snap, &full);
        if (mascot_mode) {
            /* Respect user's Mascot Color choice (`Theme` / `Rose` / `Ink`) with ZERO milky washout! */
            VoxMascotColorMode cm = h->cfg.debug_mascot_color;
            bool use_accent = (cm != VOX_MASCOT_COLOR_INK);
            VoxRgb theme_acc = pal[0];
            double lum = 0.2126 * theme_acc.r + 0.7152 * theme_acc.g + 0.0722 * theme_acc.b;
            if (lum < 0.36) {
                /* Lift only genuinely dark colors slightly so they stay legible over dark scrim */
                double lift = (0.36 - lum) * 0.45;
                theme_acc.r = CLAMP(theme_acc.r + (1.0 - theme_acc.r) * lift, 0.0, 1.0);
                theme_acc.g = CLAMP(theme_acc.g + (1.0 - theme_acc.g) * lift, 0.0, 1.0);
                theme_acc.b = CLAMP(theme_acc.b + (1.0 - theme_acc.b) * lift, 0.0, 1.0);
            }
            const VoxRgb *acc_ptr = (cm == VOX_MASCOT_COLOR_THEME) ? &theme_acc : NULL;
            double mr = 27.0 * (0.76 + 0.24 * enter);
            vox_render_mascot_rose(cr, cx, cy, mr, &h->mascot_pose, acc_ptr, use_accent);

            if (has_mwarn) {
                VoxPosition pos = h->cfg.position;
                bool above = !(pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT);
                PangoLayout *ly = pango_cairo_create_layout(cr);
                PangoFontDescription *fd = pango_font_description_new();
                pango_font_description_set_family(fd, "Inter, Noto Sans, Sans");
                pango_font_description_set_weight(fd, PANGO_WEIGHT_SEMIBOLD);
                pango_font_description_set_absolute_size(fd, 13.0 * PANGO_SCALE);
                pango_layout_set_font_description(ly, fd);
                pango_layout_set_text(ly, h->mascot_warn_text, -1);
                int tw = 0, th = 0;
                pango_layout_get_pixel_size(ly, &tw, &th);
                double wy = above ? (pill_top - (double)th - 10.0) : (pill_bot + 10.0);
                cairo_set_source_rgba(cr, 0.98, 0.94, 0.90, 0.94 * enter);
                cairo_move_to(cr, round(cx - (double)tw * 0.5), round(wy));
                pango_cairo_show_layout(cr, ly);
                pango_font_description_free(fd);
                g_object_unref(ly);
            }
        }
        if (has_cap) {
            VoxPosition pos = h->cfg.position;
            bool place_above = !(pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT);
            VoxCaptionAlign align = VOX_CAP_ALIGN_CENTER;
            double anchor_x = cx;
            if (pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_TOP_LEFT) {
                align    = VOX_CAP_ALIGN_LEFT;
                anchor_x = mascot_mode ? (cx - 24.0) : pill_left;
            } else if (pos == VOX_POS_BOTTOM_RIGHT || pos == VOX_POS_TOP_RIGHT) {
                align    = VOX_CAP_ALIGN_RIGHT;
                anchor_x = mascot_mode ? (cx + 24.0) : pill_right;
            }
            double max_cap_w = fmax(pw, 360.0) * CAPTION_WIDTH_MULT;
            vox_caption_draw(
                h->caption,
                cr,
                round(anchor_x),
                round(place_above ? pill_top : pill_bot),
                max_cap_w,
                place_above,
                align
            );
        }
        cairo_destroy(cr);
    }
}

static void rosie_glow_canvas_class_init(RosieGlowCanvasClass *klass) {
    GTK_WIDGET_CLASS(klass)->snapshot = rosie_glow_canvas_snapshot;
}

static void rosie_glow_canvas_init(RosieGlowCanvas *self) {
    gtk_widget_set_can_target(GTK_WIDGET(self), FALSE);
}

static GtkWidget *rosie_glow_canvas_new(HudApp *hud) {
    RosieGlowCanvas *self = g_object_new(ROSIE_TYPE_GLOW_CANVAS, NULL);
    self->hud = hud;
    return GTK_WIDGET(self);
}

static void on_draw_wave(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    HudApp *h = (HudApp *)userdata;
    double vals[NUM_BARS];
    for (size_t i = 0; i < NUM_BARS; i++) vals[i] = h->bar_springs[i].value;
    vox_render_waveform(cr, (double)w, (double)h_px, h->mode, h->edit_mode, h->active_lang, h->anim_time, vals, NUM_BARS, &h->cfg, &h->theme);
}

static void on_draw_lang(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    HudApp *h = (HudApp *)userdata;
    const char *to_code = h->active_lang ? h->active_lang : h->cfg.primary_language;
    vox_render_lang_switch(
        cr, (double)w, (double)h_px,
        h->prev_lang, to_code, vox_language_display_name(to_code),
        h->lang_spring.value, &h->cfg, &h->theme
    );
}

static void on_draw_progress(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    HudApp *h = (HudApp *)userdata;
    if (h->auto_hide_secs <= 0.0) return;
    double elapsed = (double)(g_get_monotonic_time() - h->mode_started_us) / 1e6;
    double frac = 1.0 - (elapsed / h->auto_hide_secs);
    vox_render_wavy_progress(cr, (double)w, (double)h_px, frac, h->anim_time, h->mode, &h->theme);
}

/* Built-in visual showcase for `rosie preview`. */
static gboolean on_preview_step(gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    static const VoxCaptionWordInput kDemo1[] = {
        { "whisper", 0.05f, 0.08f, 0.06f },
        { "softly,", 0.10f, 0.14f, 0.12f },
        { "speak",   0.40f, 0.48f, 0.44f },
        { "normal,", 0.42f, 0.50f, 0.45f },
    };
    static const VoxCaptionWordInput kDemo2[] = {
        { "whisper", 0.05f, 0.08f, 0.06f },
        { "softly,", 0.10f, 0.14f, 0.12f },
        { "speak",   0.40f, 0.48f, 0.44f },
        { "normal,", 0.42f, 0.50f, 0.45f },
        { "or",      0.52f, 0.62f, 0.58f },
        { "SHOUT",   0.92f, 1.00f, 0.94f },
        { "LOUD!",   0.95f, 1.00f, 0.90f },
    };
    switch (h->preview_step++) {
        case 0:
            hud_on_asr_state(h, VOX_ASR_RECORDING);
            vox_caption_set_kinetic(h->caption, kDemo1, G_N_ELEMENTS(kDemo1), h->cfg.preview_expressive);
            return G_SOURCE_CONTINUE;
        case 1:
            vox_caption_set_kinetic(h->caption, kDemo2, G_N_ELEMENTS(kDemo2), h->cfg.preview_expressive);
            return G_SOURCE_CONTINUE;
        case 2:
            hud_on_asr_state(h, VOX_ASR_TRANSCRIBING);
            gtk_label_set_text(GTK_LABEL(h->proc_label), "Polishing");
            vox_caption_set_plain(
                h->caption,
                "Whisper softly, speak normal, or shout loud — buttery 144 Hz spring captions.",
                VOX_CAP_STREAMING
            );
            return G_SOURCE_CONTINUE;
        case 3:
            h->edit_mode = true;
            hud_on_asr_state(h, VOX_ASR_TRANSCRIBING);
            gtk_label_set_text(GTK_LABEL(h->proc_label), "Editing");
            vox_caption_set_plain(
                h->caption,
                "Voice Edit mode shifts to a warm gold-rose glow so you always know you're transforming text.",
                VOX_CAP_STREAMING
            );
            return G_SOURCE_CONTINUE;
        default:
            g_application_quit(G_APPLICATION(gtk_window_get_application(GTK_WINDOW(h->win))));
            return G_SOURCE_REMOVE;
    }
}

static void on_chat_hud_submit(const char *text, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (h && text && *text) hud_spawn_chat_or_look(h, false, text);
}

static void on_chat_hud_close(void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h) return;
    hud_cancel_active_chat(h, false);
    /* Always release the microphone if Chat closes mid-listen so recording never sticks invisibly! */
    if (h->asr_state == VOX_ASR_RECORDING || h->asr_state == VOX_ASR_TRANSCRIBING ||
        h->mode == VOX_MODE_RECORDING || h->mode == VOX_MODE_TRANSCRIBING) {
        h->auto_stop_active = false;
        h->auto_stop_fired  = true;
        g_unlink(h->paths.wake_session);
        vox_asr_backend()->cancel_recording();
    }
    vox_compositor_reset_submap();
}

static void on_chat_ui_snap(const RosieChatSnapshot *snap, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !snap) return;
    if (h->chat_hud) {
        rosie_chat_hud_on_snapshot(h->chat_hud, snap);
    }
    if (h->net_server) {
        VwpChatSnapMsg vs;
        memset(&vs, 0, sizeof(vs));
        vs.active       = snap->active;
        vs.phase        = (uint8_t)snap->phase;
        vs.task_running = snap->task_running;
        vs.seq          = snap->seq;
        vs.turn_count   = (uint16_t)snap->turn_count;
        rosie_strlcpy(vs.last_user, snap->last_user, sizeof(vs.last_user));
        rosie_strlcpy(vs.last_rosie, snap->last_rosie, sizeof(vs.last_rosie));
        rosie_strlcpy(vs.active_task, snap->active_task, sizeof(vs.active_task));
        rosie_server_broadcast_chat_snap(h->net_server, &vs);
    }
}

static void on_activate(GtkApplication *app, gpointer userdata) {
    HudApp *h = (HudApp *)userdata;

    h->css_provider = gtk_css_provider_new();
    g_autofree char *css = vox_theme_build_css(&h->theme);
    gtk_css_provider_load_from_string(h->css_provider, css);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(h->css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );

    h->win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(h->win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(h->win), TRUE);
    gtk_widget_set_focusable(h->win, FALSE);
    g_signal_connect(h->win, "map",     G_CALLBACK(hud_apply_click_through), NULL);
    g_signal_connect(h->win, "realize", G_CALLBACK(hud_apply_click_through), NULL);

    rosie_overlay_init(GTK_WINDOW(h->win), "rosie-hud", false);

    h->overlay = gtk_overlay_new();

    h->glow_area = rosie_glow_canvas_new(h);
    gtk_widget_set_hexpand(h->glow_area, TRUE);
    gtk_widget_set_vexpand(h->glow_area, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(h->overlay), h->glow_area);

    h->wrapper = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    h->shell   = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(h->shell, "hud-shell");
    gtk_widget_set_halign(h->shell, GTK_ALIGN_CENTER);

    GtkWidget *top_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_set_valign(top_row, GTK_ALIGN_CENTER);

    h->timer_label = gtk_label_new("0:00");
    gtk_widget_add_css_class(h->timer_label, "hud-timer");
    gtk_widget_set_valign(h->timer_label, GTK_ALIGN_CENTER);

    h->status_label = gtk_label_new("");
    gtk_widget_add_css_class(h->status_label, "hud-status");
    gtk_widget_set_valign(h->status_label, GTK_ALIGN_CENTER);
    gtk_widget_set_visible(h->status_label, FALSE);

    h->wave_overlay = gtk_overlay_new();
    gtk_widget_set_hexpand(h->wave_overlay, TRUE);
    gtk_widget_set_valign(h->wave_overlay, GTK_ALIGN_CENTER);

    h->wave_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->wave_area), 140);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->wave_area), 30);
    gtk_widget_set_hexpand(h->wave_area, TRUE);
    gtk_widget_set_valign(h->wave_area, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->wave_area), on_draw_wave, h, NULL);
    gtk_overlay_set_child(GTK_OVERLAY(h->wave_overlay), h->wave_area);

    h->proc_label = gtk_label_new("");
    gtk_widget_add_css_class(h->proc_label, "hud-proc-label");
    gtk_widget_set_halign(h->proc_label, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(h->proc_label, GTK_ALIGN_CENTER);
    gtk_widget_set_visible(h->proc_label, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(h->wave_overlay), h->proc_label);

    h->lang_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->lang_area), 184);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->lang_area), 30);
    gtk_widget_set_hexpand(h->lang_area, TRUE);
    gtk_widget_set_valign(h->lang_area, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->lang_area), on_draw_lang, h, NULL);
    gtk_widget_set_visible(h->lang_area, FALSE);

    h->chip_label = gtk_label_new("");
    gtk_widget_add_css_class(h->chip_label, "hud-chip");
    gtk_widget_set_valign(h->chip_label, GTK_ALIGN_CENTER);
    gtk_widget_set_visible(h->chip_label, FALSE);

    gtk_box_append(GTK_BOX(top_row), h->timer_label);
    gtk_box_append(GTK_BOX(top_row), h->status_label);
    gtk_box_append(GTK_BOX(top_row), h->wave_overlay);
    gtk_box_append(GTK_BOX(top_row), h->lang_area);
    gtk_box_append(GTK_BOX(top_row), h->chip_label);

    h->warn_label = gtk_label_new("");
    gtk_widget_add_css_class(h->warn_label, "hud-warning-banner");
    gtk_label_set_wrap(GTK_LABEL(h->warn_label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(h->warn_label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(h->warn_label), 56);
    gtk_label_set_xalign(GTK_LABEL(h->warn_label), 0.0f);
    gtk_widget_set_visible(h->warn_label, FALSE);

    h->progress_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->progress_area), 8);
    gtk_widget_set_hexpand(h->progress_area, TRUE);
    gtk_widget_set_margin_top(h->progress_area, 8);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->progress_area), on_draw_progress, h, NULL);
    gtk_widget_set_visible(h->progress_area, FALSE);

    gtk_box_append(GTK_BOX(h->shell), top_row);
    gtk_box_append(GTK_BOX(h->shell), h->warn_label);
    gtk_box_append(GTK_BOX(h->shell), h->progress_area);

    gtk_box_append(GTK_BOX(h->wrapper), h->shell);
    gtk_overlay_add_overlay(GTK_OVERLAY(h->overlay), h->wrapper);
    gtk_overlay_set_clip_overlay(GTK_OVERLAY(h->overlay), h->wrapper, FALSE);

    hud_apply_position(h);

    gtk_window_set_child(GTK_WINDOW(h->win), h->overlay);
    gtk_widget_set_opacity(h->win, 0.0);
    gtk_widget_set_visible(h->win, FALSE);

    if (h->preview_mode) {
        on_preview_step(h);
        h->preview_timer_id = g_timeout_add_seconds(3, on_preview_step, h);
    } else {
        /* Watch $XDG_RUNTIME_DIR/voxtype/ via kernel inotify -> zero polling CPU! */
        g_autoptr(GFile) dir = g_file_new_for_path(h->paths.dir);
        h->dir_monitor = g_file_monitor_directory(dir, G_FILE_MONITOR_NONE, NULL, NULL);
        if (h->dir_monitor) {
            g_signal_connect(h->dir_monitor, "changed", G_CALLBACK(on_runtime_dir_changed), h);
        }
        /* Watch ~/.config/rosie/ via kernel inotify -> instant hot-reload from Quick Settings! */
        if (h->config_path) {
            g_autofree char *cdir = g_path_get_dirname(h->config_path);
            g_autoptr(GFile) cgf  = g_file_new_for_path(cdir);
            h->cfg_monitor = g_file_monitor_directory(cgf, G_FILE_MONITOR_NONE, NULL, NULL);
            if (h->cfg_monitor) {
                g_signal_connect(h->cfg_monitor, "changed", G_CALLBACK(on_config_dir_changed), h);
            }
        }
        /* Start built-in ASR engine in-process if compiled with ASR_BACKEND=builtin,
         * otherwise connect to external Voxtype audio.sock.
         */
        if (vox_asr_backend()->daemon_start) {
            h->asr_daemon = vox_asr_backend()->daemon_start(
                &h->cfg, &h->paths, h->preview, on_builtin_audio_level, h
            );
        } else {
            try_connect_audio_sock(h);
        }

        /* Sync initial state if ASR daemon is already recording when HUD starts. */
        VoxAsrState st = vox_asr_backend()->get_state(&h->paths);
        if (st != VOX_ASR_IDLE) {
            hud_on_asr_state(h, st);
        } else {
            hud_sync_wake_listener(h);
        }

        /* Initialize Milestone 12 Local Meeting Engine + Ambient Corner HUD + Call Auto-Nudge */
        h->meeting     = vox_meeting_engine_new(&h->cfg, &h->paths);
        if (h->asr_daemon && vox_asr_backend()->daemon_set_audio_done_cb) {
            vox_asr_backend()->daemon_set_audio_done_cb(h->asr_daemon, on_asr_audio_done_learn_owner, h);
        }
        h->meeting_hud = vox_meeting_hud_new(app, h->meeting, &h->cfg, &h->theme);
        h->call_nudge_timer_id = g_timeout_add_seconds(6, on_call_nudge_timer, h);
        vox_compositor_shortcuts_daemon_start(&h->cfg);

        /* Milestone 13 Dev Visual Radar (`[debug] cu_radar`, 0% overhead while false) */
        h->cu_radar = rosie_cu_radar_create(app);
        if (h->cu_radar && h->cfg.debug_cu_radar) {
            rosie_cu_radar_set_enabled(h->cu_radar, true);
        }

        /* Milestone 13.5 Live Hybrid Linux Agent + Unified Wild Rose HUD (0% CPU while idle!) */
        h->agent     = rosie_linux_agent_new(&h->cfg, &h->paths, on_agent_ui_snap, h);
        h->agent_hud = vox_agent_hud_new(app, h->agent, &h->cfg, &h->theme);
        vox_agent_hud_set_tts(h->agent_hud, h->tts);
        h->chat_hud  = rosie_chat_hud_new(app, &h->cfg, &h->theme, on_chat_hud_submit, on_chat_hud_close, h);
        rosie_chat_hud_set_tts(h->chat_hud, h->tts);
        rosie_linux_agent_set_chat_cb(h->agent, on_chat_ui_snap, h);
        rosie_linux_agent_set_stream_tts_cb(h->agent, on_chat_stream_tts, h);
        rosie_linux_agent_set_capture_veil_cb(h->agent, hud_on_capture_veil, h);
        rosie_linux_agent_set_privacy_policy_cb(h->agent, hud_on_privacy_policy, h);

        /* Milestone 60: Unify Meeting Engine with Dynamic Brain, HUD Capture Veil,
         * Per-Call Nudge Cooldown & Language-Agnostic Voice Control! */
        vox_meeting_engine_set_brain(h->meeting, hud_meeting_brain_fn, h);
        vox_meeting_engine_set_veil(h->meeting, hud_on_capture_veil, h);
        vox_meeting_hud_set_nudge_dismiss_cb(h->meeting_hud, hud_on_call_nudge_dismissed, h);
        rosie_linux_agent_set_meeting_host(h->agent, hud_meeting_is_active_fn, hud_meeting_voice_action_cb, h);
        rosie_linux_agent_set_meeting_companion_cb(h->agent, hud_meeting_snap_json_cb, hud_meeting_companion_op_cb, h);
        hud_sync_agent_live_flags(h);
        hud_sync_network_server(h);
        hud_sync_remote_client(h);
    }
}

typedef struct {
    HudApp          *h;
    bool             veiled;
    bool             any_visible;
    bool             done;
    bool             abandoned;
    pthread_mutex_t  mu;
    pthread_cond_t   cv;
} CaptureVeilReq;

static bool hud_apply_capture_veil_main(HudApp *h, bool veiled) {
    if (!h) return false;
    h->capture_veiled = veiled;
    bool any = false;
    if (h->win && gtk_widget_get_visible(h->win)) {
        double cur_op = CLAMP(h->opacity_spring.value, 0.0, 1.0);
        gtk_widget_set_opacity(h->win, veiled ? 0.0 : cur_op);
        gtk_widget_queue_draw(h->win);
        any = true;
    }
    if (h->chat_hud && rosie_chat_hud_set_capture_veil(h->chat_hud, veiled))       any = true;
    if (h->agent_hud && vox_agent_hud_set_capture_veil(h->agent_hud, veiled))      any = true;
    if (h->meeting_hud && vox_meeting_hud_set_capture_veil(h->meeting_hud, veiled)) any = true;
    if (any) {
        GdkDisplay *disp = gdk_display_get_default();
        if (disp) {
            gdk_display_flush(disp);
            gdk_display_sync(disp);
        }
    }
    return any;
}

static gboolean on_capture_veil_main(gpointer data) {
    CaptureVeilReq *req = (CaptureVeilReq *)data;
    if (!req) return G_SOURCE_REMOVE;
    pthread_mutex_lock(&req->mu);
    if (req->abandoned || !req->h ||
        atomic_load_explicit(&req->h->shutting_down, memory_order_acquire)) {
        req->done = true;
        bool should_free = req->abandoned;
        pthread_cond_signal(&req->cv);
        pthread_mutex_unlock(&req->mu);
        if (should_free) {
            pthread_cond_destroy(&req->cv);
            pthread_mutex_destroy(&req->mu);
            free(req);
        }
        return G_SOURCE_REMOVE;
    }
    HudApp *h = req->h;
    bool veiled = req->veiled;
    pthread_mutex_unlock(&req->mu);

    bool any = hud_apply_capture_veil_main(h, veiled);

    pthread_mutex_lock(&req->mu);
    req->any_visible = any;
    req->done = true;
    bool should_free = req->abandoned;
    pthread_cond_signal(&req->cv);
    pthread_mutex_unlock(&req->mu);
    /* If the caller timed out while we were veiling, restore HUD immediately so it never stays invisible! */
    if (should_free && veiled) {
        (void)hud_apply_capture_veil_main(h, false);
    }
    if (should_free) {
        pthread_cond_destroy(&req->cv);
        pthread_mutex_destroy(&req->mu);
        free(req);
    }
    return G_SOURCE_REMOVE;
}

static bool hud_on_capture_veil(bool veiled, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) return false;
    if (g_main_context_is_owner(g_main_context_default())) {
        return hud_apply_capture_veil_main(h, veiled);
    }
    CaptureVeilReq *req = (CaptureVeilReq *)calloc(1u, sizeof(CaptureVeilReq));
    if (!req) return false;
    req->h = h;
    req->veiled = veiled;
    pthread_mutex_init(&req->mu, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&req->cv, &attr);
    pthread_condattr_destroy(&attr);

    g_idle_add_full(G_PRIORITY_HIGH, on_capture_veil_main, req, NULL);

    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_nsec += 120000000L; /* 120 ms safety cap so shutdown can never block */
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&req->mu);
    while (!req->done) {
        if (pthread_cond_timedwait(&req->cv, &req->mu, &ts) == ETIMEDOUT) break;
    }
    bool any = req->any_visible;
    bool finished = req->done;
    if (!finished) req->abandoned = true;
    pthread_mutex_unlock(&req->mu);

    if (finished) {
        pthread_cond_destroy(&req->cv);
        pthread_mutex_destroy(&req->mu);
        free(req);
    }
    return any;
}

static gboolean on_tts_auto_listen_main(gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || h->preview_mode || !h->agent ||
        atomic_load_explicit(&h->shutting_down, memory_order_acquire)) {
        return G_SOURCE_REMOVE;
    }
    RosieAgentState st = rosie_linux_agent_get_state(h->agent);
    bool want_chat = rosie_linux_agent_is_chatting(h->agent);
    bool want_ask  = h->cfg.tts_auto_listen && (st == ROSIE_AGENT_ASKING || st == ROSIE_AGENT_CONFIRMING);
    if (want_chat) {
        rosie_linux_agent_chat_set_phase(h->agent, ROSIE_CHAT_PHASE_LISTENING);
    }
    if (want_chat || want_ask) {
        hud_begin_handsfree_listen(h);
    }
    return G_SOURCE_REMOVE;
}

static void on_tts_ask_done(bool completed, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (h && !atomic_load_explicit(&h->shutting_down, memory_order_acquire)) {
        hud_sync_agent_live_flags(h);
    }
    if (completed && h && !atomic_load_explicit(&h->shutting_down, memory_order_acquire)) {
        g_idle_add_full(G_PRIORITY_DEFAULT, on_tts_auto_listen_main, h, NULL);
    }
}

static void on_agent_ui_snap(const RosieAgentSnapshot *snap, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !snap) return;
    /* Avoid stacking two Wild Rose overlays on top of each other when RosieChatHud is active
     * (RosieChatHud displays parallel background task progress cleanly; yield to agent_hud
     * ONLY for urgent Tier-2 Confirm or ASK prompts!).
     */
    bool chat_owns_stage = (h->chat_hud && rosie_chat_hud_is_visible(h->chat_hud) &&
                            snap->state != ROSIE_AGENT_CONFIRMING &&
                            snap->state != ROSIE_AGENT_ASKING);
    if (h->agent_hud && !chat_owns_stage) {
        vox_agent_hud_on_snapshot(h->agent_hud, snap);
    }
    if (h->net_server) {
        VwpAgentSnapMsg vs;
        memset(&vs, 0, sizeof(vs));
        vs.state     = (uint8_t)snap->state;
        vs.phase     = (uint8_t)snap->phase;
        vs.step      = (uint16_t)snap->step;
        vs.max_steps = (uint16_t)snap->max_steps;
        rosie_strlcpy(vs.channel, snap->channel, sizeof(vs.channel));
        rosie_strlcpy(vs.status_line, snap->status_line, sizeof(vs.status_line));
        rosie_strlcpy(vs.prompt_text, snap->prompt_text, sizeof(vs.prompt_text));
        rosie_strlcpy(vs.last_notice, snap->last_notice, sizeof(vs.last_notice));
        rosie_server_broadcast_agent_snap(h->net_server, &vs);

        /* H-02: When entering Tier-2 confirmation, register a single-use random confirmation
         * challenge with rosie_server so remote VWP_MSG_APPROVAL_RESP must prove req_id + code. */
        if (snap->state == ROSIE_AGENT_CONFIRMING && snap->prompt_text[0] &&
            strcmp(snap->prompt_text, h->last_tts_prompt) != 0) {
            uint8_t rb[2] = {0, 0};
            if (rosie_tls_random_bytes(rb, sizeof(rb))) {
                uint32_t code_num = (((uint32_t)rb[0] << 8) | (uint32_t)rb[1]) % 10000u;
                g_mutex_lock(&h->approval_mu);
                uint32_t rid = ++h->approval_req_seq;
                if (rid == 0u) rid = ++h->approval_req_seq;
                h->pending_approval_req_id = rid;
                g_mutex_unlock(&h->approval_mu);

                VwpApprovalReqMsg areq;
                memset(&areq, 0, sizeof(areq));
                areq.req_id = rid;
                rosie_strlcpy(areq.action, "confirm", sizeof(areq.action));
                rosie_strlcpy(areq.detail, snap->prompt_text, sizeof(areq.detail));
                snprintf(areq.tier2_code, sizeof(areq.tier2_code), "%04u", (unsigned)code_num);
                (void)rosie_server_send_approval_req(h->net_server, &areq);
                rosie_secure_zero(areq.tier2_code, sizeof(areq.tier2_code));
            }
        } else if (snap->state != ROSIE_AGENT_CONFIRMING) {
            g_mutex_lock(&h->approval_mu);
            h->pending_approval_req_id = 0u;
            g_mutex_unlock(&h->approval_mu);
        }
    } else if (snap->state != ROSIE_AGENT_CONFIRMING) {
        g_mutex_lock(&h->approval_mu);
        h->pending_approval_req_id = 0u;
        g_mutex_unlock(&h->approval_mu);
    }
    if (!h->tts || h->preview_mode || !h->cfg.tts_enabled) {
        h->last_tts_agent_state = snap->state;
        return;
    }

/* Suppress redundant agent DONE/notice TTS while continuous Chat owns the voice channel!
     * Chat already receives task results in memory and flashes a 2.8s green pulse on ChatHud;
     * firing a second TTS from the agent mid-flight cuts off Chat mid-sentence and causes echo repeats. */
    bool chat_owns_voice = (h->agent && rosie_linux_agent_is_chatting(h->agent));

    if (snap->state == ROSIE_AGENT_STOPPED) {
        if (!chat_owns_voice) {
            rosie_tts_stop(h->tts);
            hud_note_tts_stopped(h);
        }
        h->last_tts_prompt[0] = '\0';
        h->last_tts_notice[0] = '\0';
    } else if ((snap->state == ROSIE_AGENT_ASKING || snap->state == ROSIE_AGENT_CONFIRMING) &&
               snap->prompt_text[0] &&
               strcmp(snap->prompt_text, h->last_tts_prompt) != 0) {
        rosie_strlcpy(h->last_tts_prompt, snap->prompt_text, sizeof(h->last_tts_prompt));
        if (h->cfg.tts_speak_ask) {
            char spoken[280];
            if (snap->state == ROSIE_AGENT_CONFIRMING) {
                snprintf(spoken, sizeof(spoken), "Should I approve: %s", snap->prompt_text);
            } else {
                rosie_strlcpy(spoken, snap->prompt_text, sizeof(spoken));
            }
            (void)hud_tts_policy_speak(h, spoken, "auto",
                                       h->cfg.tts_auto_listen ? on_tts_ask_done : NULL, h, NULL);
        }
    } else if (snap->state == ROSIE_AGENT_DONE && h->last_tts_agent_state != ROSIE_AGENT_DONE &&
               snap->status_line[0]) {
        if (!chat_owns_voice) {
            if (h->cfg.tts_speak_notify) {
                (void)hud_tts_policy_speak(h, snap->status_line, "auto", NULL, NULL, NULL);
            }
        } else {
            /* Continuous Chat handoff: when an info-gathering / substantive background task
             * finishes with real extracted findings, speak them cleanly once TTS/mic are idle
             * (never cutting off Chat mid-sentence!) and re-arm hands-free listen for follow-ups. */
            bool substantive = (strcmp(snap->status_line, "Done.") != 0 &&
                                (rosie_agent_goal_requires_reading(snap->goal) ||
                                 strlen(snap->status_line) > 28u));
            if (substantive && !rosie_tts_is_speaking(h->tts) && h->asr_state == VOX_ASR_IDLE) {
                (void)hud_tts_policy_speak(h, snap->status_line, "auto",
                                           on_tts_ask_done, h, NULL);
            }
        }
    } else if (h->cfg.tts_speak_notify && !chat_owns_voice) {
        if (snap->last_notice[0] && strcmp(snap->last_notice, h->last_tts_notice) != 0 &&
            strncmp(snap->last_notice, "Steer:", 6) != 0 &&
            strncmp(snap->last_notice, "Steering:", 9) != 0) {
            rosie_strlcpy(h->last_tts_notice, snap->last_notice, sizeof(h->last_tts_notice));
            (void)hud_tts_policy_speak(h, snap->last_notice, "auto", NULL, NULL, NULL);
        }
    }
    if (snap->state != ROSIE_AGENT_ASKING && snap->state != ROSIE_AGENT_CONFIRMING) {
        h->last_tts_prompt[0] = '\0';
    }
    h->last_tts_agent_state = snap->state;
}

/* Lightweight async call-activity probe for optional Smart Call Nudge */
typedef struct {
    HudApp *h;
    char    app[64];
    bool    found;
} CallProbeMsg;

static bool hud_meeting_brain_fn(const char *sys_prompt, const char *user_prompt,
                                 int max_tokens, char *out, size_t out_cap, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->agent) return false;
    return rosie_linux_agent_think_text(h->agent, sys_prompt, user_prompt, max_tokens, out, out_cap);
}

static bool hud_meeting_is_active_fn(void *userdata) {
    HudApp *h = (HudApp *)userdata;
    return h && h->meeting && vox_meeting_is_active(h->meeting);
}

static bool hud_meeting_voice_action_cb(int intent_id, const char *arg,
                                        char *reply_out, size_t reply_cap, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->meeting || !vox_meeting_is_active(h->meeting)) return false;
    switch (intent_id) {
        case ROSIE_MEET_INTENT_BOOKMARK:
            vox_meeting_trigger_bookmark(h->meeting);
            if (reply_out && reply_cap > 0u) rosie_strlcpy(reply_out, "Slide bookmarked.", reply_cap);
            return true;
        case ROSIE_MEET_INTENT_NOTE:
            if (arg && *arg) {
                vox_meeting_add_note(h->meeting, arg);
                if (reply_out && reply_cap > 0u) rosie_strlcpy(reply_out, "Note saved.", reply_cap);
                return true;
            }
            return false;
        case ROSIE_MEET_INTENT_ASK:
            vox_meeting_ask(h->meeting, (arg && *arg) ? arg : "Summarize the meeting so far.", 0);
            if (reply_out && reply_cap > 0u) rosie_strlcpy(reply_out, "Checking the meeting transcript.", reply_cap);
            return true;
        case ROSIE_MEET_INTENT_SUMMARIZE:
            vox_meeting_ask(h->meeting, "Summarize what I just missed in 3 short bullets.", 120000);
            if (reply_out && reply_cap > 0u) rosie_strlcpy(reply_out, "Summarizing the last two minutes.", reply_cap);
            return true;
        case ROSIE_MEET_INTENT_PAUSE:
        case ROSIE_MEET_INTENT_RESUME: {
            VoxMeetingSnapshot snap;
            vox_meeting_snapshot(h->meeting, &snap);
            bool want_pause = (intent_id == ROSIE_MEET_INTENT_PAUSE);
            if (snap.paused != want_pause) vox_meeting_toggle_pause(h->meeting);
            if (reply_out && reply_cap > 0u) {
                rosie_strlcpy(reply_out, want_pause ? "Meeting paused." : "Meeting resumed.", reply_cap);
            }
            return true;
        }
        case ROSIE_MEET_INTENT_STOP:
            vox_meeting_finish(h->meeting, (arg && *arg) ? arg : NULL, NULL, NULL);
            hud_sync_agent_live_flags(h);
            if (reply_out && reply_cap > 0u) rosie_strlcpy(reply_out, "Finishing and summarizing the meeting.", reply_cap);
            return true;
        default:
            return false;
    }
}

static bool hud_meeting_snap_json_cb(char *json_out, size_t json_cap, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!json_out || json_cap < 32u) return false;
    if (!h || !h->meeting) {
        rosie_strlcpy(json_out, "{\"active\":false}", json_cap);
        return true;
    }
    VoxMeetingSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    vox_meeting_snapshot(h->meeting, &snap);

    const char *cap_str = rosie_meeting_capture_name(snap.capture_mode);
    const char *sub_str = rosie_subtitle_mode_name(snap.subtitle_mode);

    RosieStr js;
    rosie_str_init(&js, 1024u);
    rosie_str_append_fmt(
        &js,
        "{\"active\":%s,\"paused\":%s,\"summarizing\":%s,\"asking\":%s,\"bookmarking\":%s,"
        "\"captureMode\":\"%s\",\"subtitleMode\":\"%s\",\"elapsedMs\":%lld,"
        "\"segments\":%zu,\"notes\":%zu,\"bookmarks\":%zu,\"meetingId\":\"",
        snap.active ? "true" : "false",
        snap.paused ? "true" : "false",
        snap.summarizing ? "true" : "false",
        snap.asking ? "true" : "false",
        snap.bookmarking ? "true" : "false",
        cap_str,
        sub_str,
        (long long)snap.elapsed_ms,
        snap.segment_count,
        snap.note_count,
        snap.bookmark_count);
    rosie_json_append_escaped(&js, snap.meeting_id);
    rosie_str_append(&js, "\",\"title\":\"");
    rosie_json_append_escaped(&js, snap.title);
    rosie_str_append(&js, "\",\"subtitleText\":\"");
    rosie_json_append_escaped(&js, snap.subtitle_text);
    rosie_str_append(&js, "\",\"subtitleSpeaker\":\"");
    rosie_json_append_escaped(&js, snap.subtitle_speaker);
    rosie_str_append(&js, "\",\"lastTranscript\":\"");
    rosie_json_append_escaped(&js, snap.last_transcript);
    rosie_str_append(&js, "\",\"lastQuestion\":\"");
    rosie_json_append_escaped(&js, snap.last_question);
    rosie_str_append(&js, "\",\"lastAnswer\":\"");
    rosie_json_append_escaped(&js, snap.last_answer);
    rosie_str_append(&js, "\",\"flashMsg\":\"");
    rosie_json_append_escaped(&js, snap.flash_msg);
    rosie_str_append(&js, "\"}");
    rosie_strlcpy(json_out, js.data ? js.data : "{\"active\":false}", json_cap);
    rosie_str_clear(&js);
    return true;
}

static bool hud_meeting_companion_op_cb(const char *op, const char *arg1, const char *arg2,
                                        char *reply_out, size_t reply_cap, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || !h->meeting || !op) return false;
    if (reply_out && reply_cap > 0u) reply_out[0] = '\0';

    if (strcmp(op, "mtg_start") == 0) {
        if (arg1 && strcmp(arg1, "subtitles") == 0) {
            bool ok = vox_meeting_start_subtitles(h->meeting);
            hud_sync_agent_live_flags(h);
            return ok;
        }
        RosieMeetingCaptureMode mode = ROSIE_MEETING_DUAL;
        bool use_ov = false;
        if (arg1 && *arg1) {
            if (strcmp(arg1, "both") == 0) { mode = ROSIE_MEETING_DUAL; use_ov = true; }
            else if (rosie_meeting_capture_parse(arg1, &mode)) { use_ov = true; }
        }
        bool ok = vox_meeting_start(h->meeting, mode, use_ov);
        hud_sync_agent_live_flags(h);
        return ok;
    }
    if (strcmp(op, "mtg_pause") == 0) {
        vox_meeting_toggle_pause(h->meeting);
        return true;
    }
    if (strcmp(op, "mtg_stop") == 0) {
        vox_meeting_finish(h->meeting, (arg1 && *arg1) ? arg1 : NULL, NULL, NULL);
        hud_sync_agent_live_flags(h);
        return true;
    }
    if (strcmp(op, "mtg_cancel") == 0) {
        vox_meeting_cancel(h->meeting);
        hud_sync_agent_live_flags(h);
        return true;
    }
    if (strcmp(op, "mtg_note") == 0 && arg1 && *arg1) {
        vox_meeting_add_note(h->meeting, arg1);
        return true;
    }
    if (strcmp(op, "mtg_bookmark") == 0) {
        vox_meeting_trigger_bookmark(h->meeting);
        return true;
    }
    if (strcmp(op, "mtg_ask") == 0) {
        int64_t recent_ms = (arg1 && *arg1) ? (int64_t)strtoll(arg1, NULL, 10) : 0;
        const char *q = (arg2 && *arg2) ? arg2 : "Summarize what I just missed in 3 short bullets.";
        vox_meeting_ask(h->meeting, q, recent_ms);
        return true;
    }
    if (strcmp(op, "mtg_subtitles") == 0) {
        RosieSubtitleMode sm = ROSIE_SUB_OFF;
        if (arg1 && strcmp(arg1, "live") == 0) vox_meeting_set_subtitles(h->meeting, ROSIE_SUB_ORIGINAL);
        else if (arg1 && *arg1 && rosie_subtitle_mode_parse(arg1, &sm)) vox_meeting_set_subtitles(h->meeting, sm);
        else vox_meeting_cycle_subtitles(h->meeting);
        return true;
    }
    if (strcmp(op, "mtg_rename_speaker") == 0 && arg1 && *arg1 && arg2 && *arg2) {
        return vox_meeting_rename_speaker(h->meeting, arg1, arg2) > 0u;
    }
    if (strcmp(op, "mtg_vault_ask") == 0 && arg1 && *arg1 && arg2 && *arg2) {
        VoxConfig csnap;
        hud_clone_cfg(h, &csnap);
        char *vdir = rosie_meeting_vault_dir(&csnap);
        RosieMeetingRecord rec;
        rosie_meeting_record_init(&rec);
        bool ok = false;
        if (vdir && rosie_meeting_load(vdir, arg1, &rec)) {
            char linked_ctx[2048] = "";
            if (h->agent) {
                (void)rosie_linux_agent_meeting_vault_context(h->agent, arg1, linked_ctx, sizeof(linked_ctx));
            }
            const char *eff_q = arg2;
            char *aug_q = NULL;
            if (linked_ctx[0]) {
                size_t cap = strlen(arg2) + strlen(linked_ctx) + 96u;
                aug_q = (char *)malloc(cap);
                if (aug_q) {
                    snprintf(aug_q, cap, "%s\n\n%s", arg2, linked_ctx);
                    eff_q = aug_q;
                }
            }
            char *ans = vox_meeting_vault_ask(&csnap, &rec, eff_q);
            free(aug_q);
            if (ans) {
                if (reply_out && reply_cap > 0u) rosie_strlcpy(reply_out, ans, reply_cap);
                free(ans);
                ok = true;
            }
        }
        rosie_meeting_record_clear(&rec);
        free(vdir);
        vox_config_clear(&csnap);
        return ok;
    }
    if (strcmp(op, "mtg_vault_resummarize") == 0 && arg1 && *arg1) {
        VoxConfig csnap;
        hud_clone_cfg(h, &csnap);
        char *vdir = rosie_meeting_vault_dir(&csnap);
        RosieMeetingRecord rec;
        rosie_meeting_record_init(&rec);
        bool ok = false;
        if (vdir && rosie_meeting_load(vdir, arg1, &rec)) {
            ok = vox_meeting_vault_resummarize(&csnap, vdir, &rec, (arg2 && *arg2) ? arg2 : NULL);
        }
        rosie_meeting_record_clear(&rec);
        free(vdir);
        vox_config_clear(&csnap);
        return ok;
    }
    return false;
}

static void hud_on_call_nudge_dismissed(const char *app_name, void *userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h) return;
    if (app_name && *app_name) {
        rosie_strlcpy(h->call_nudge_dismissed_app, app_name, sizeof(h->call_nudge_dismissed_app));
    }
    h->call_nudge_shown_for_call = true;
}

static gboolean on_call_probe_done(gpointer data) {
    CallProbeMsg *m = (CallProbeMsg *)data;
    if (m && m->h && !atomic_load_explicit(&m->h->shutting_down, memory_order_acquire)) {
        m->h->call_nudge_inflight = false;
        if (!m->found) {
            /* Call ended -> re-arm nudge cleanly for the next call session! */
            m->h->call_nudge_shown_for_call = false;
            m->h->call_nudge_dismissed_app[0] = '\0';
        } else if (m->h->meeting_hud && m->h->cfg.meeting_call_nudge) {
            bool dismissed = m->h->call_nudge_dismissed_app[0] &&
                             rosie_str_ieq(m->h->call_nudge_dismissed_app, m->app);
            if (!dismissed && !m->h->call_nudge_shown_for_call) {
                m->h->call_nudge_shown_for_call = true;
                vox_meeting_hud_show_call_nudge(m->h->meeting_hud, m->app);
            }
        }
    }
    free(m);
    return G_SOURCE_REMOVE;
}

static gpointer call_probe_thread(gpointer data) {
    CallProbeMsg *m = (CallProbeMsg *)data;
    if (m && m->h && !atomic_load_explicit(&m->h->shutting_down, memory_order_acquire)) {
        const RosieLoopbackBackend *lb = rosie_loopback_backend();
        if (lb && lb->detect_active_call) {
            m->found = lb->detect_active_call(m->app, sizeof(m->app));
        }
    }
    if (!m || !m->h || atomic_load_explicit(&m->h->shutting_down, memory_order_acquire)) {
        free(m);
        return NULL;
    }
    g_idle_add_full(G_PRIORITY_DEFAULT, on_call_probe_done, m, NULL);
    return NULL;
}

static gboolean on_call_nudge_timer(gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    if (!h || atomic_load_explicit(&h->shutting_down, memory_order_acquire)) {
        return G_SOURCE_CONTINUE;
    }
    hud_reap_finished_threads(h);
    hud_sync_agent_live_flags(h);
    if (h->tts)   (void)rosie_tts_unload_idle(h->tts, 180u);
    if (h->agent) (void)rosie_linux_agent_reclaim_idle(h->agent, 180u);
    if (!h->cfg.meeting_call_nudge || h->call_nudge_inflight) {
        return G_SOURCE_CONTINUE;
    }
    if (h->meeting && vox_meeting_is_active(h->meeting)) return G_SOURCE_CONTINUE;
    h->call_nudge_inflight = true;
    CallProbeMsg *m = (CallProbeMsg *)calloc(1, sizeof(CallProbeMsg));
    if (!m) { h->call_nudge_inflight = false; return G_SOURCE_CONTINUE; }
    m->h = h;
    if (!hud_spawn_tracked_thread(h, "rosie-call-probe", call_probe_thread, m)) {
        h->call_nudge_inflight = false;
        free(m);
    }
    return G_SOURCE_CONTINUE;
}

static gboolean on_hud_unix_signal(gpointer userdata) {
    GApplication *app = G_APPLICATION(userdata);
    if (app) g_application_quit(app);
    return G_SOURCE_CONTINUE;
}

int vox_hud_run(const VoxHudOptions *opts) {
    HudApp h = {0};
    g_mutex_init(&h.cfg_mu);
    g_mutex_init(&h.remote_mu);
    g_mutex_init(&h.approval_mu);
    g_mutex_init(&h.voice_turn_mu);
    g_mutex_init(&h.policy_mu);
    g_mutex_init(&h.bg_mu);
    h.policy_tts_gain = 1.0f;
    h.policy_halo     = ROSIE_HALO_OWNER;
    atomic_store_explicit(&h.agent_meeting_active, false, memory_order_relaxed);
    atomic_store_explicit(&h.agent_playback_active, false, memory_order_relaxed);
    atomic_store_explicit(&h.shutting_down, false, memory_order_relaxed);
    atomic_store_explicit(&h.chat_turn_gen, 0u, memory_order_relaxed);
    h.config_path       = opts->config_path ? g_strdup(opts->config_path) : vox_config_default_path();
    h.position_override = g_strdup(opts->position_override);
    h.palette_override  = g_strdup(opts->palette_override);
    h.colors_path       = vox_theme_colors_path();
    h.preview_mode      = opts->preview_mode;

    vox_paths_init(&h.paths);
    vox_config_load(&h.cfg, h.config_path, h.position_override, h.palette_override);
    vox_theme_load(&h.theme, h.colors_path);

    h.config_mtime         = vox_file_mtime_us(h.config_path);
    h.colors_mtime         = vox_file_mtime_us(h.colors_path);
    h.last_notice_mtime    = vox_file_mtime_us(h.paths.last_notice);
    h.last_pause_buf_mtime = vox_file_mtime_us(h.paths.pause_buffer);
    h.max_duration_secs    = vox_asr_backend()->max_duration_secs();
    h.caption              = vox_caption_new();
    h.preview              = opts->preview_mode ? NULL : vox_preview_backend()->create();
    h.wake                 = opts->preview_mode ? NULL : vox_wake_backend()->create();
    h.tts                  = opts->preview_mode ? NULL : rosie_tts_new(NULL);
    h.active_lang          = vox_active_language(&h.paths, &h.cfg);

    vox_spring_init(&h.opacity_spring, 0.0, 210.0, 29.0);
    vox_spring_init(&h.enter_spring,   0.0, 220.0, 31.0);
    vox_spring_init(&h.lang_spring,    1.0, 210.0, 24.0);
    vox_spring_init(&h.vol_spring,     0.0, 250.0, 21.0);
    vox_spring_init(&h.pill_w_spring,  282.0, 240.0, 32.0);
    h.last_pill_req_w  = -1;
    h.last_edge_margin = -1;
    for (size_t i = 0; i < NUM_BARS; i++) {
        vox_spring_init(&h.bar_springs[i], 0.08, 330.0, 22.0);
    }
    rosie_mascot_init(&h.mascot, 0);

    const char *app_id = opts->preview_mode ? "io.github.rosie.Preview" : "io.github.rosie.Hud";
    GApplicationFlags flags = opts->preview_mode ? G_APPLICATION_NON_UNIQUE : G_APPLICATION_DEFAULT_FLAGS;
    GtkApplication *app = gtk_application_new(app_id, flags);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &h);

    /* Register graceful SIGTERM / SIGINT handlers so systemd stop / Ctrl-C cleanly tears down. */
    guint sigterm_id = g_unix_signal_add(SIGTERM, on_hud_unix_signal, app);
    guint sigint_id  = g_unix_signal_add(SIGINT,  on_hud_unix_signal, app);

    /* Pass 0 args so GTK does not reject rosie CLI flags like --position. */
    int rc = g_application_run(G_APPLICATION(app), 0, NULL);

    if (sigterm_id) g_source_remove(sigterm_id);
    if (sigint_id)  g_source_remove(sigint_id);

    /* C-12: Fence off new background spawns & idle callbacks FIRST before tearing down state. */
    atomic_store_explicit(&h.shutting_down, true, memory_order_release);

    hud_stop_ticking(&h);
    hud_close_audio_socket(&h);
    vox_compositor_shortcuts_daemon_stop();
    rosie_media_reset();
    if (h.call_nudge_timer_id) {
        g_source_remove(h.call_nudge_timer_id);
        h.call_nudge_timer_id = 0;
    }
    if (h.playback_poll_id) {
        g_source_remove(h.playback_poll_id);
        h.playback_poll_id = 0;
    }
    if (h.srv_status_timer_id) {
        g_source_remove(h.srv_status_timer_id);
        h.srv_status_timer_id = 0;
    }
    if (h.audio_reconnect_id) {
        g_source_remove(h.audio_reconnect_id);
        h.audio_reconnect_id = 0;
    }
    if (h.preview_timer_id) {
        g_source_remove(h.preview_timer_id);
        h.preview_timer_id = 0;
    }
    g_clear_object(&h.dir_monitor);
    g_clear_object(&h.cfg_monitor);

    /* Stop external producers and abort in-flight agent/TTS work so tracked worker threads exit promptly. */
    if (h.wake) {
        vox_wake_backend()->destroy(h.wake);
        h.wake = NULL;
        h.wake_running = false;
    }
    if (h.asr_daemon && vox_asr_backend()->daemon_stop) {
        vox_asr_backend()->daemon_stop(h.asr_daemon);
        h.asr_daemon = NULL;
    }
    if (h.preview) {
        vox_preview_backend()->destroy(h.preview);
        h.preview = NULL;
    }
    if (h.net_server) {
        rosie_server_stop(h.net_server);
        h.net_server = NULL;
    }
    hud_srv_desktop_audio_toggle(false, &h);
    if (h.agent) {
        rosie_linux_agent_stop(h.agent);
        rosie_linux_agent_cancel_chat(h.agent);
        rosie_linux_agent_chat_end(h.agent);
    }
    if (h.tts) {
        rosie_tts_stop(h.tts);
    }
    /* C-12: Join ALL tracked background worker threads (chat-turn, call-probe, async VRAM/remote/server)
     * BEFORE destroying meeting, agent, tts, remote_cli, cfg, or stack-allocated HudApp! */
    hud_join_all_tracked_threads(&h);

    if (h.meeting_hud) {
        vox_meeting_hud_free(h.meeting_hud);
        h.meeting_hud = NULL;
    }
    if (h.meeting) {
        vox_meeting_engine_free(h.meeting);
        h.meeting = NULL;
    }
    if (h.cu_radar) {
        rosie_cu_radar_destroy(h.cu_radar);
        h.cu_radar = NULL;
    }
    if (h.chat_hud) {
        rosie_chat_hud_free(h.chat_hud);
        h.chat_hud = NULL;
    }
    if (h.agent_hud) {
        vox_agent_hud_free(h.agent_hud);
        h.agent_hud = NULL;
    }
    if (h.agent) {
        rosie_linux_agent_set_privacy_policy_cb(h.agent, NULL, NULL);
        rosie_linux_agent_set_remote(h.agent, NULL);
        rosie_linux_agent_free(h.agent);
        h.agent = NULL;
    }
    if (h.tts) {
        rosie_tts_set_remote_fn_ex(h.tts, NULL, NULL, NULL, NULL);
        rosie_tts_free(h.tts);
        h.tts = NULL;
    }
    g_mutex_lock(&h.remote_mu);
    RosieRemoteClient *rem_final = h.remote_cli;
    h.remote_cli = NULL;
    g_mutex_unlock(&h.remote_mu);
    if (rem_final) {
        rosie_remote_destroy(rem_final);
    }
    if (vox_llm_backend()->unload) {
        vox_llm_backend()->unload();
    }
    vox_caption_free(h.caption);
    h.caption = NULL;
    g_clear_pointer(&h.glow_rgba, g_free);
    if (h.css_provider) {
        GdkDisplay *disp = gdk_display_get_default();
        if (disp) {
            gtk_style_context_remove_provider_for_display(disp, GTK_STYLE_PROVIDER(h.css_provider));
        }
        g_clear_object(&h.css_provider);
    }
    g_object_unref(app);

    vox_config_clear(&h.cfg);
    rosie_secure_zero(h.srv_token_active, sizeof(h.srv_token_active));
    rosie_secure_zero(h.srv_pq_pin_active, sizeof(h.srv_pq_pin_active));
    rosie_secure_zero(h.rem_token_active, sizeof(h.rem_token_active));
    rosie_secure_zero(h.rem_pq_pin_active, sizeof(h.rem_pq_pin_active));
    vox_paths_clear(&h.paths);
    g_free(h.config_path);
    g_free(h.position_override);
    g_free(h.palette_override);
    g_free(h.colors_path);
    g_free(h.active_lang);
    g_free(h.prev_lang);
    g_free(h.mascot_warn_text);
    g_mutex_lock(&h.voice_turn_mu);
    if (h.last_voice_pcm) {
        rosie_secure_zero(h.last_voice_pcm, h.last_voice_n_pcm * sizeof(float));
        free(h.last_voice_pcm);
        h.last_voice_pcm = NULL;
        h.last_voice_n_pcm = 0u;
    }
    g_mutex_unlock(&h.voice_turn_mu);
    g_mutex_clear(&h.bg_mu);
    g_mutex_clear(&h.policy_mu);
    g_mutex_clear(&h.voice_turn_mu);
    g_mutex_clear(&h.approval_mu);
    g_mutex_clear(&h.remote_mu);
    g_mutex_clear(&h.cfg_mu);
    return rc;
}
