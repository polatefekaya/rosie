/* Native 144 Hz Single-Morphing-Pill Quick-Settings HUD for Rosie (GTK4 + layer-shell).
 *
 * Design principles (zero nested pills, zero 3-row stack confusion, 100% live visual previews):
 *  - ONE frosted smoked-obsidian glass pill (`rosie-hud` namespace -> real Hyprland blur)
 *    with a fluid feathered luminous glow & edge shimmer gliding behind the active item
 *    (ZERO inner capsule box!).
 *  - Browse Mode:
 *      Pill      -> Categories (`Audio · HUD · Model · Language · Wake · Controls`)
 *      Floating  -> ONE clean horizontal option wheel + 1-line plain-English description
 *  - Edit Mode (↑ or Enter on an option):
 *      Pill      -> Smoothly spring-morphs width & cross-fades INTO the active adjuster
 *                   (live PipeWire dB gate bar, luminous gradient slider, or choice strip!)
 *      Floating  -> Live visual preview showing WHAT that setting actually touches
 *                   (bezel margin ruler, 7-dot screen map, live waveform, kinetic caption
 *                   comparison, before->after cleanup demo, detected GPU/VRAM specs!).
 */
#include "settings.h"
#include "model_studio.h"

#include "asr/asr.h"
#include "audio/audio.h"
#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_codec.h"
#include "core/rosie_cu_bridge.h"
#include "core/rosie_glow.h"
#include "core/rosie_hub_model.h"
#include "core/rosie_hw.h"
#include "core/rosie_iot.h"
#include "core/rosie_mascot.h"
#include "core/rosie_os_actions.h"
#include "core/rosie_pqc.h"
#include "core/rosie_qr.h"
#include "core/rosie_remote.h"
#include "core/rosie_shortcuts.h"
#include "core/rosie_skills.h"
#include "core/rosie_speaker.h"
#include "core/rosie_synth.h"
#include "core/rosie_tls.h"
#include "core/rosie_tts.h"
#include "core/rosie_vault_ui.h"
#include "mascot_render.h"
#include "physics.h"
#include "render.h"
#include "state.h"
#include "theme.h"
#include "ui_list.h"
#include "ui_pill.h"

#include <cairo.h>
#include <errno.h>
#include <glib.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SET_SURF_W               1440
#define SET_SURF_H               520
#define SET_CENTER_W             1160
#define SET_CENTER_H             460
#define SET_GLOW_TEX_W           320
#define SET_GLOW_TEX_H           80
#define SET_PILL_HUB_W           580.0
#define SET_PILL_BROWSE_W_ROSIE  900.0
#define SET_PILL_BROWSE_W_SYSTEM 760.0
#define SET_PILL_SLIDER_W        448.0
#define SET_PILL_CHOICE_W        486.0
#define SET_PILL_STUDIO_W        496.0
#define SET_PILL_ENROLL_W        486.0
#define SET_PILL_H               46
#define SET_ROSIE_CATS           9
#define SET_SYSTEM_CATS          6
#define SET_CAT_COUNT            (SET_ROSIE_CATS + SET_SYSTEM_CATS)
#define SET_CAT_PROFILES         7
#define SET_MAX_OPTS             12
#define SET_OPT_SPACING          152.0
#define SET_CHOICE_SPACING       108.0
#define SET_VOICE_BARS           22
#define SET_ENROLL_SECS          5.0
#define SET_ENROLL_SAMPLES       80000u
#define SET_ENROLL_TARGET_SAMPLES 76800u
#define SET_MAX_SCAN_VLMS        16
#define SET_MAX_SCAN_VOICES      16
#define TEXT_CACHE_CAP           160
#define TEXT_CACHE_PAD           4.0

typedef struct {
    char            key[96];
    cairo_surface_t *mask;      /* CAIRO_FORMAT_A8 crisp HiDPI glyph mask */
    cairo_surface_t *blur_mask; /* CAIRO_FORMAT_A8 pre-blurred depth-of-field mask (0 ms/frame!) */
    double           w;
    double           h;
    double           scale;
} CachedMask;

typedef enum {
    OPT_BOOL = 0,
    OPT_SLIDER,
    OPT_CHOICE,
    OPT_SHORTCUT,
    OPT_ACTION,
} OptKind;

typedef enum {
    /* Audio */
    OID_NOISE_GATE = 0,
    OID_PAUSE_MEDIA,
    OID_MIC_GAIN,
    OID_CEILING_DB,
    OID_PREVIEW_ENABLED,
    OID_PREVIEW_INTERVAL,
    OID_SOUND_FX,
    OID_SOUND_VOL,
    /* HUD */
    OID_POSITION,
    OID_THEME,
    OID_GLOW_INTENSITY,
    OID_CAPTIONS,
    OID_EDGE_MARGIN,
    OID_SIDE_MARGIN,
    OID_AUTO_HIDE,
    OID_DEBUG_MASCOT,       /* hidden developer-only toggle unlocked via Ctrl+Shift+D */
    OID_DEBUG_MASCOT_COLOR, /* hidden developer-only mascot color style (Theme / Rose / Ink) */
    OID_DEBUG_CU_RADAR,     /* hidden developer-only live CU tile/tracker visual radar HUD */
    /* Model & Compute (System Scope) */
    OID_MODEL_STUDIO,
    OID_LLM_PROVIDER,
    OID_HW_TIER,
    OID_LLM_N_CTX,
    OID_LLM_THREADS,
    OID_REMOVE_MODELS,
    OID_CLEANUP_MODE,
    OID_SPECULATIVE,
    OID_KV_CACHE,
    OID_APP_AWARE,
    OID_SCREEN_CTX,
    OID_IDLE_UNLOAD,
    OID_ON_DEMAND,
    OID_GAME_MODE,
    /* Language */
    OID_PRIMARY_LANG,
    OID_SECONDARY_LANG,
    OID_TRANSLATE_TARGET,
    OID_PRIMARY_THEME,
    OID_SECONDARY_THEME,
    /* Wake */
    OID_WAKE_ENABLED,
    OID_WAKE_THRESHOLD,
    OID_WAKE_VERIFY,
    OID_WAKE_COOLDOWN,
    OID_AUTO_STOP,
    OID_SILENCE_MS,
    OID_MAX_WAIT_MS,
    OID_AUTO_STOP_TOGGLE,
    /* Controls */
    OID_VOICE_CMDS,
    OID_TRAILING_SEND,
    OID_TRAILING_SPACE,
    OID_RESTORE_CLIP,
    OID_MAX_RECORD,
    OID_DOUBLE_TAP,
    OID_HIST_RAM,
    OID_HIST_DISK,
    /* Meeting */
    OID_MTG_CAPTURE,
    OID_MTG_ARCHIVE,
    OID_MTG_TEMPLATE,
    OID_MTG_NUDGE,
    OID_MTG_SUBTITLES,
    OID_MTG_DIARIZE,
    OID_MTG_INDICATOR,
    OID_MTG_RUN_SUBS,
    OID_MTG_TRANSCRIBE,
    OID_MTG_VAULT,
    /* Agent (Milestone 13 & 15) */
    OID_AG_ENABLED,
    OID_AG_SKILLS,
    OID_AG_SAFETY,
    OID_AG_MAX_STEPS,
    OID_AG_OCR,
    OID_AG_VISION,
    OID_AG_UIJIT,
    OID_AG_WATCH,
    OID_AG_RESET_JIT,
    /* Voice / TTS (Milestone 14 & Pluggable TTS Engines) */
    OID_TTS_ENABLED,
    OID_TTS_ENGINE,
    OID_TTS_VOICE,
    OID_TTS_SPEED,
    OID_TTS_VOL,
    OID_TTS_STEPS,
    OID_TTS_ASK,
    OID_TTS_NOTIFY,
    OID_TTS_AUTO_LISTEN,
    OID_TTS_TEST,
    /* Shortcuts (Keys) */
    OID_SC_MEETING_HUB,
    OID_SC_MEETING_SUBS,
    OID_SC_MEETING_FILE,
    OID_SC_MEETING_VAULT,
    OID_SC_TRANSLATE,
    OID_SC_EDIT,
    OID_SC_HISTORY,
    OID_SC_SETTINGS,
    OID_SC_PASTE_LAST,
    /* Privacy (M63-M64 / M73) */
    OID_PRIV_INCOGNITO,
    OID_PRIV_AUTO_HUSH,
    OID_PRIV_IDLE_LOCK,
    OID_PRIV_QUIET_HOURS,
    OID_PRIV_QUIET_START,
    OID_PRIV_QUIET_END,
    OID_PRIV_PANIC_LOCK,
    OID_PRIV_VAULT_PRIV,
    OID_PRIV_VAULT_SHARED,
    OID_PRIV_VAULT_ENCRYPT,
    OID_PRIV_VAULT_RECONCILE,
    OID_PRIV_AUDIT_VERIFY,
    /* Profiles (M62 / M65 / M73 / M76) */
    OID_PROF_MANAGE,
    OID_PROF_RENAME,
    OID_PROF_ENROLL,
    OID_PROF_ROLE,
    OID_PROF_LANG,
    OID_PROF_VOICE,
    OID_PROF_AGENT_PROMPT,
    OID_PROF_REMOVE,
    /* Smart Home (M69 / M73 / M76: Simultaneous Dual MQTT + Home Assistant + Auto-Discovery) */
    OID_IOT_MQTT_ON,
    OID_IOT_MQTT_HOST,
    OID_IOT_MQTT_PORT,
    OID_IOT_MQTT_PASS,
    OID_IOT_HA_ON,
    OID_IOT_HA_URL,
    OID_IOT_HA_TOKEN,
    OID_IOT_DISCOVER,
    OID_IOT_DEVICES,
    /* Network */
    OID_SRV_ENABLED,
    OID_PAIR_HOST,
    OID_PAIR_REMOTE,
    OID_SRV_PQ_PIN,
    OID_BRIDGE_TOKEN,
    OID_SRV_PORT,
    OID_REM_CODEC,
    OID_SRV_WAKE,
    OID_SRV_GAME_PAUSE,
    OID_REM_FALLBACK,
} OptId;

typedef struct {
    OptId       id;
    const char *label;
    const char *desc;
    OptKind     kind;
    double      min_v;
    double      max_v;
    double      step_v;
    bool        uses_mic_meter;
} SettingOpt;

typedef struct {
    const char  *name;
    SettingOpt   opts[SET_MAX_OPTS];
    int          opt_count;
} SettingCat;

/* Dual-Scope Category Registry:
 *  - Scope 0 (Rosie, indices 0..6): Everyday personal UX & behavior (HUD, Voice, Dictation, Wake, Agent, Meeting, Keys)
 *  - Scope 1 (System, indices 7..11): Underlying engine, models, compute & hardware (Models, Compute, Engines, Signal, Network)
 * Toggle cleanly with `Tab` or by clicking the `System ⇥` / `Rosie ⇥` switcher on the right edge of the pill.
 */
static const SettingCat kCategories[SET_CAT_COUNT] = {
    /* ==================== SCOPE 0: ROSIE (Everyday UX) ==================== */
    {
        .name = "HUD",
        .opt_count = 7,
        .opts = {
            { OID_POSITION,           "Position",     "Which screen edge or corner Rosie anchors to",                OPT_CHOICE,   0.0,    6.0,   1.0, false },
            { OID_THEME,              "Theme",        "3-color ambient glow & waveform color spectrum",              OPT_CHOICE,   0.0,    6.0,   1.0, false },
            { OID_GLOW_INTENSITY,     "Glow",         "Brightness of the bezel-welded ambient light aura",           OPT_SLIDER,   0.0,    1.8,   0.1, false },
            { OID_CAPTIONS,           "Captions",     "How your speaking volume scales live floating typography",    OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_EDGE_MARGIN,        "Edge Margin",  "Distance between the floating glass pill and screen edge",    OPT_SLIDER,   8.0,   64.0,   4.0, false },
            { OID_SIDE_MARGIN,        "Side Margin",  "Horizontal inset when anchored to a left or right corner",    OPT_SLIDER,   8.0,   96.0,   4.0, false },
            { OID_AUTO_HIDE,          "Auto-Hide",    "How long the completion pill stays visible before fading",    OPT_SLIDER,   1.5,   10.0,   0.5, false },
            { OID_DEBUG_MASCOT,       "Mascot · Dev", "Hidden debug toggle: pill-less Wild Rose mascot HUD",         OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_DEBUG_MASCOT_COLOR, "Mascot Color", "Mascot ink style: follow Theme, Wild Rose, or Monochrome Ink", OPT_CHOICE,  0.0,    2.0,   1.0, false },
            { OID_DEBUG_CU_RADAR,     "CU Radar · Dev","Hidden debug toggle: live tile & moving-object tracker overlay", OPT_BOOL,  0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Voice",
        .opt_count = 10,
        .opts = {
            { OID_TTS_ENABLED,        "Rosie Voice",  "Local neural speech synthesis (0 MB GPU VRAM)",               OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_TTS_VOICE,          "Speaker",      "Rosie's local voice style (auto-discovered voice_styles)",    OPT_CHOICE,   0.0,    4.0,   1.0, false },
            { OID_TTS_SPEED,          "Speak Rate",   "Natural voice playback tempo (1.08× recommended)",            OPT_SLIDER,  0.75,   1.50,  0.05, false },
            { OID_TTS_VOL,            "Voice Vol",    "Playback loudness of Rosie's spoken replies",                 OPT_SLIDER,  0.10,   1.00,  0.05, false },
            { OID_TTS_ASK,            "Speak Asks",   "Speak agent questions & confirmation prompts aloud",          OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_TTS_NOTIFY,         "Speak Alerts", "Speak agent stage updates & completion summaries aloud",      OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_TTS_AUTO_LISTEN,    "Auto-Listen",  "Hands-free conversation: auto-open mic right after asks",     OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_TTS_TEST,           "Test Voice",   "Play local speech sample",                                    OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_SOUND_FX,           "Tactile SFX",  "Subtle synthesized wood/glass micro-sounds on actions",       OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_SOUND_VOL,          "SFX Volume",   "Volume of tactile micro-sounds",                              OPT_SLIDER,   0.10,   1.0,  0.05, false },
        },
    },
    {
        .name = "Dictation",
        .opt_count = 10,
        .opts = {
            { OID_PRIMARY_LANG,       "Primary",      "Default spoken language on startup",                          OPT_CHOICE,   0.0,    9.0,   1.0, false },
            { OID_SECONDARY_LANG,     "Secondary",    "Second language toggled via RCtrl + RAlt + RShift",           OPT_CHOICE,   0.0,    9.0,   1.0, false },
            { OID_TRANSLATE_TARGET,   "Translate To", "Target language for one-pass `rosie translate`",              OPT_CHOICE,   0.0,   10.0,   1.0, false },
            { OID_PRIMARY_THEME,      "Primary Glow", "Ambient glow palette when Primary language is active",        OPT_CHOICE,   0.0,    6.0,   1.0, false },
            { OID_SECONDARY_THEME,    "Second Glow",  "Ambient glow palette when Secondary language is active",      OPT_CHOICE,   0.0,    6.0,   1.0, false },
            { OID_CLEANUP_MODE,       "Cleanup",      "How much filler & punctuation cleanup Rosie applies",         OPT_CHOICE,   0.0,    3.0,   1.0, false },
            { OID_APP_AWARE,          "App-Aware",    "Adapt formatting for terminals, IDEs, chat, and prose",       OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_PREVIEW_ENABLED,    "Live Preview", "Show real-time floating captions while you speak",            OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_VOICE_CMDS,         "Voice Cmds",   "Enable spoken 'cancel dictation' and language commands",      OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_TRAILING_SEND,      "Trailing Send","Say 'send it' at the end to paste and press Enter",           OPT_BOOL,     0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Wake",
        .opt_count = 8,
        .opts = {
            { OID_WAKE_ENABLED,       "Hey Rosie",    "Hands-free local ONNX wake-word listener (~1% CPU)",          OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_WAKE_THRESHOLD,     "Sensitivity",  "Higher = stricter (fewer false triggers), lower = easier",    OPT_SLIDER,  0.25,   0.85,  0.05, false },
            { OID_WAKE_VERIFY,        "Wake Verify",  "Stage-2 audio gate to block speaker false triggers",          OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_WAKE_COOLDOWN,      "Cooldown",     "Minimum wait between consecutive wake-word triggers",         OPT_SLIDER,  500.,  6000., 250.0, false },
            { OID_AUTO_STOP,          "Auto-Stop",    "Automatically finish wake-word dictation after silence",      OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_SILENCE_MS,         "Silence Wait", "Pause duration before auto-stop finishes your dictation",     OPT_SLIDER, 1200.,  6000., 200.0, false },
            { OID_MAX_WAIT_MS,        "No-Speech Wait","Cancel timeout if you don't start speaking after wake",      OPT_SLIDER, 3000., 20000., 500.0, false },
            { OID_AUTO_STOP_TOGGLE,   "Toggle Stop",  "Also auto-stop on silence for manual hotkey recordings",      OPT_BOOL,     0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Agent",
        .opt_count = 8,
        .opts = {
            { OID_AG_ENABLED,         "Agent Mode",   "Enable voice & CLI autonomous hybrid desktop agent",          OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_AG_SKILLS,          "Skills",       "Browse, toggle, or manage saved Markdown voice skills",       OPT_CHOICE,   0.0,    1.0,   1.0, false },
            { OID_TTS_ENGINE,         "TTS Model",    "Pluggable local speech engine (Supertonic / Chatterbox / Qwen3)", OPT_CHOICE, 0.0, 1.0, 1.0, false },
            { OID_AG_SAFETY,          "Safety Tier",  "Strict confirms writes, Balanced auto-runs safe tasks",       OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_AG_MAX_STEPS,       "Step Budget",  "Maximum autonomous steps per mission (or Unlimited)",         OPT_CHOICE,   0.0,    4.0,   1.0, false },
            { OID_AG_WATCH,           "Watch Alerts", "Send milestone updates when watched CLIs/builds settle",      OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_AG_UIJIT,           "UI-JIT Learn", "Compile & replay verified workflows at 0 LLM calls",          OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_AG_RESET_JIT,       "UI-JIT Cache", "Clear learned topological workflow graph (uijit.bin)",        OPT_CHOICE,   0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Meeting",
        .opt_count = 10,
        .opts = {
            { OID_MTG_CAPTURE,        "Capture",      "Dual (Mic + System) for calls or System Only for videos",     OPT_CHOICE,   0.0,    1.0,   1.0, false },
            { OID_MTG_ARCHIVE,        "Audio Store",  "Text-Only (private) or seekable Opus archive (~11 MB/hr)",    OPT_CHOICE,   0.0,    1.0,   1.0, false },
            { OID_MTG_TEMPLATE,       "Template",     "Default structured summary template for finished meetings",   OPT_CHOICE,   0.0,    5.0,   1.0, false },
            { OID_MTG_NUDGE,          "Call Nudge",   "Show gentle corner toast when a Zoom/Meet/Discord call runs", OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_MTG_SUBTITLES,      "Subtitles",    "Live borderless system-audio captions or translation",        OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_MTG_DIARIZE,        "Diarize",      "Cluster remote voices into Speaker 1, Speaker 2, etc.",       OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_MTG_INDICATOR,      "Live Mascot",  "Subtle top-right corner mascot while a meeting is recording", OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_MTG_RUN_SUBS,       "Start Subs",   "Start live subtitles now",                                    OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_MTG_TRANSCRIBE,     "Transcribe",   "Transcribe audio or video",                                   OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_MTG_VAULT,          "Meeting Vault","Browse saved meetings",                                       OPT_ACTION,   0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Privacy",
        .opt_count = 10,
        .opts = {
            { OID_PRIV_INCOGNITO,     "Incognito",     "Zero disk writes",                                           OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_PRIV_AUTO_HUSH,     "Auto-Hush",     "Mute over private apps",                                     OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_PRIV_IDLE_LOCK,     "Idle Lock",     "Auto-lock after idle",                                       OPT_CHOICE,   0.0,    4.0,   1.0, false },
            { OID_PRIV_QUIET_HOURS,   "Quiet Hours",   "Softer TTS at night",                                        OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_PRIV_PANIC_LOCK,    "Lock Now",      "Lock Rosie immediately",                                     OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_PRIV_VAULT_PRIV,    "Private Vault", "Open private folder",                                        OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_PRIV_VAULT_SHARED,  "Shared Vault",  "Open shared folder",                                         OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_PRIV_VAULT_ENCRYPT, "Encrypt Vault", "Opt-in RSE2 encryption for new Drop-Vault uploads",          OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_PRIV_VAULT_RECONCILE,"Sync Vault",   "Reconcile Drop-Vault files & semantic SQLite index",         OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_PRIV_AUDIT_VERIFY,  "Audit Log",     "Verify audit hash chain",                                    OPT_ACTION,   0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Profiles",
        .opt_count = 8,
        .opts = {
            { OID_PROF_MANAGE,        "Profile",       "Switch active speaker",                                      OPT_CHOICE,   0.0,    1.0,   1.0, false },
            { OID_PROF_RENAME,        "Rename",        "Give this profile a custom name",                            OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_PROF_ENROLL,        "Enroll",        "5s live mic voiceprint",                                     OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_PROF_ROLE,          "Role",          "Speaker permission tier",                                    OPT_CHOICE,   0.0,    3.0,   1.0, false },
            { OID_PROF_LANG,          "Language",      "Preferred spoken language",                                  OPT_CHOICE,   0.0,    5.0,   1.0, false },
            { OID_PROF_VOICE,         "Voice",         "Preferred TTS voice",                                        OPT_CHOICE,   0.0,    5.0,   1.0, false },
            { OID_PROF_AGENT_PROMPT,  "Agent Prompt",  "Per-profile instructions for Rosie (paste from clipboard)",  OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_PROF_REMOVE,        "Remove",        "Delete selected profile",                                    OPT_ACTION,   0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Keys",
        .opt_count = 9,
        .opts = {
            { OID_SC_MEETING_HUB,     "Meeting Hub",  "Open Meeting Launcher or live Action Strip",                  OPT_SHORTCUT, 0.0,    1.0,   1.0, false },
            { OID_SC_MEETING_SUBS,    "Live Subtitles","1-tap System-Only live subtitles & translation",             OPT_SHORTCUT, 0.0,    1.0,   1.0, false },
            { OID_SC_MEETING_FILE,    "Transcribe",   "Open native file picker to transcribe local audio/video",     OPT_SHORTCUT, 0.0,    1.0,   1.0, false },
            { OID_SC_MEETING_VAULT,   "Meeting Vault","Open the 144 Hz Meeting Vault & Reader directly",             OPT_SHORTCUT, 0.0,    1.0,   1.0, false },
            { OID_SC_TRANSLATE,       "Translate",    "One-pass speech-to-translated-text dictation",                OPT_SHORTCUT, 0.0,    1.0,   1.0, false },
            { OID_SC_EDIT,            "Voice Edit",   "Transform highlighted selection by voice",                    OPT_SHORTCUT, 0.0,    1.0,   1.0, false },
            { OID_SC_HISTORY,         "History",      "Open History Picker (Tab switches to Meetings)",              OPT_SHORTCUT, 0.0,    1.0,   1.0, false },
            { OID_SC_SETTINGS,        "Rosie Menu",   "Open Rosie Main Menu Hub & Quick Settings",                   OPT_SHORTCUT, 0.0,    1.0,   1.0, false },
            { OID_SC_PASTE_LAST,      "Paste Last",   "Re-paste the most recent dictation",                          OPT_SHORTCUT, 0.0,    1.0,   1.0, false },
        },
    },

    /* ==================== SCOPE 1: SYSTEM (Engine, Models & Compute) ==================== */
    {
        .name = "Models",
        .opt_count = 6,
        .opts = {
            { OID_MODEL_STUDIO,       "Model Studio", "External providers, custom models, adaptive controls & bindings", OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_LLM_PROVIDER,       "Provider",     "Local built-in engine, OpenAI-compatible API, or Remote PC",  OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_HW_TIER,            "Main Model",   "Active local model profile or Remote Server thin-client",     OPT_CHOICE,   0.0,    3.0,   1.0, false },
            { OID_AG_VISION,          "Visual Model", "On-demand VLM grounder (Auto / Off / any local GGUF+mmproj)", OPT_CHOICE,   0.0,    1.0,   1.0, false },
            { OID_TTS_ENGINE,         "TTS Model",    "Pluggable local speech engine (auto-discovered in models/tts)",OPT_CHOICE,  0.0,    1.0,   1.0, false },
            { OID_REMOVE_MODELS,      "Remove Models","Delete local cached GGUF models to reclaim disk space",       OPT_CHOICE,   0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Compute",
        .opt_count = 7,
        .opts = {
            { OID_LLM_N_CTX,          "Context",      "Model context window tokens (larger = deeper agent memory)",  OPT_CHOICE,   0.0,    4.0,   1.0, false },
            { OID_KV_CACHE,           "KV Cache",     "Key-value cache precision (FP16 recommended for accuracy)",   OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_SPECULATIVE,        "Fast Draft",   "Use speculative draft decoding for faster token output",      OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_LLM_THREADS,        "CPU Threads",  "Worker threads for local inference (Auto = hardware optimum)",OPT_CHOICE,   0.0,    4.0,   1.0, false },
            { OID_IDLE_UNLOAD,        "Idle Unload",  "Automatically free GPU VRAM after being idle",                OPT_CHOICE,   0.0,    4.0,   1.0, false },
            { OID_ON_DEMAND,          "On-Demand",    "Unload model from VRAM immediately after every dictation",    OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_GAME_MODE,          "Game Mode",    "Auto-unload VRAM when a game or high GPU load is detected",   OPT_BOOL,     0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Engines",
        .opt_count = 7,
        .opts = {
            { OID_AG_OCR,             "Local OCR",    "Pure-C17 ONNX OCR text grounding (0 MB GPU VRAM)",            OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_SCREEN_CTX,         "Screen Spell", "0-VRAM active-window vision reference for exact spellings",   OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_TTS_STEPS,          "TTS Quality",  "Neural speech flow-matching steps (Fast / Crisp / Studio)",   OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_TRAILING_SPACE,     "Trailing Space","Append a space after pasting so back-to-back dictations flow",OPT_BOOL,    0.0,    1.0,   1.0, false },
            { OID_RESTORE_CLIP,       "Restore Clip", "Preserve your previous clipboard contents after pasting",     OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_HIST_RAM,           "RAM History",  "Number of recent dictations kept in fast memory",             OPT_CHOICE,   0.0,    7.0,   1.0, false },
            { OID_HIST_DISK,          "Disk History", "Persist recent dictations across reboots for History Picker", OPT_CHOICE,   0.0,    7.0,   1.0, false },
        },
    },
    {
        .name = "Signal",
        .opt_count = 7,
        .opts = {
            { OID_NOISE_GATE,         "Noise Gate",   "Ignore room & fan noise quieter than this dB threshold",      OPT_SLIDER, -60.0,  -10.0,   2.0, true  },
            { OID_MIC_GAIN,           "Mic Gain",     "Boost or attenuate microphone input sensitivity",             OPT_SLIDER,   0.5,    3.0,   0.1, true  },
            { OID_CEILING_DB,         "Ceiling",      "Loudness level that hits 100% waveform & SHOUT caption size", OPT_SLIDER, -18.0,   -1.0,   1.0, true  },
            { OID_PAUSE_MEDIA,        "Pause Media",  "Auto-pause YouTube/Spotify while speaking, resume on send",   OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_PREVIEW_INTERVAL,   "Preview Rate", "How often live preview refreshes while speaking",             OPT_SLIDER, 250.0, 1000.0,  50.0, false },
            { OID_MAX_RECORD,         "Max Record",   "Safety cap on maximum single recording duration",             OPT_CHOICE,   0.0,    4.0,   1.0, false },
            { OID_DOUBLE_TAP,         "Double-Tap",   "Double-tap hotkey window for pause/resume",                   OPT_SLIDER, 200.0,  800.0,  20.0, false },
        },
    },
    {
        .name = "Smart Home",
        .opt_count = 9,
        .opts = {
            { OID_IOT_MQTT_ON,        "MQTT",         "Enable local MQTT broker",                                    OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_IOT_MQTT_HOST,      "MQTT Host",    "Paste broker IP or hostname",                                 OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_IOT_MQTT_PORT,      "MQTT Port",    "MQTT TCP port (1883 / 8883)",                                 OPT_CHOICE,   0.0,    1.0,   1.0, false },
            { OID_IOT_MQTT_PASS,      "MQTT Auth",    "Paste or clear MQTT password",                                OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_IOT_HA_ON,          "Home Asst",    "Enable Home Assistant REST API",                              OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_IOT_HA_URL,         "HA URL",       "Paste Home Assistant URL",                                    OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_IOT_HA_TOKEN,       "HA Token",     "Paste or clear HA bearer token",                              OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_IOT_DISCOVER,       "Discover",     "Auto-sync devices from HA & MQTT",                            OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_IOT_DEVICES,        "Devices",      "Inspect or remove synced devices",                            OPT_CHOICE,   0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Network",
        .opt_count = 10,
        .opts = {
            { OID_SRV_ENABLED,        "Host Server",  "Serve TLS 1.3 API",                                           OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_PAIR_HOST,          "Pair Device",  "QR, Link, Secret Key & Host Key",                             OPT_CHOICE,   0.0,    5.0,   1.0, false },
            { OID_PAIR_REMOTE,        "Connect",      "Paste link & test TLS",                                       OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_SRV_PQ_PIN,         "PQ Key (Adv)", "Optional post-quantum key (Auto by default)",                 OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_BRIDGE_TOKEN,       "Bridge Token", "Copy browser bridge token",                                   OPT_ACTION,   0.0,    1.0,   1.0, false },
            { OID_SRV_PORT,           "Port",         "Server TCP port",                                             OPT_SLIDER, 7000.0, 9000.0,  10.0, false },
            { OID_REM_CODEC,          "Codec",        "Remote audio wire codec",                                     OPT_CHOICE,   0.0,    2.0,   1.0, false },
            { OID_SRV_WAKE,           "Remote Wake",  "Wake idle model remotely",                                    OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_SRV_GAME_PAUSE,     "Game Pause",   "Pause remote during games",                                   OPT_BOOL,     0.0,    1.0,   1.0, false },
            { OID_REM_FALLBACK,       "Fallback",     "Use local if offline",                                        OPT_BOOL,     0.0,    1.0,   1.0, false },
        },
    },
};

static const char *const kPosNames[]      = { "bottom-center", "bottom-left", "bottom-right", "top-center", "top-left", "top-right", "center" };
static const char *const kPosLabels[]     = { "Bottom", "Bot-Left", "Bot-Right", "Top", "Top-Left", "Top-Right", "Center" };
static const char *const kThemeNames[]    = { "rose", "gemini", "aurora", "sunset", "crimson", "matugen", "custom" };
static const char *const kThemeLabels[]   = { "Rose", "Gemini", "Aurora", "Sunset", "Crimson", "Matugen", "Custom" };
static const char *const kStopLabels[]    = { "Start", "Mid", "Glow" };
static const char *const kChanLabels[]    = { "Hue", "Sat", "Light" };
static const char *const kCapNames[]      = { "char", "word", "off" };
static const char *const kCapLabels[]     = { "Per-Char", "Per-Word", "Static" };
static const char *const kMascotNames[]      = { "off", "playful", "calm" };
static const char *const kMascotLabels[]     = { "Off (Pill)", "Playful", "Calm" };
static const char *const kMascotColorNames[] = { "theme", "rose", "ink" };
static const char *const kMascotColorLabels[]= { "Theme", "Wild Rose", "Chalk Ink" };
static const char *const kCapRowLabels[]  = { "Style", "Min", "Max", "Curve" };
static const VoxCleanupMode kCleanupModes[] = {
    VOX_CLEANUP_POLISHED, VOX_CLEANUP_FAITHFUL, VOX_CLEANUP_MINIMAL, VOX_CLEANUP_OFF
};
static const char *const kCleanupNames[]  = { "polished", "faithful", "minimal", "off" };
static const char *const kCleanupLabels[] = { "Polished", "Faithful", "Minimal", "Off" };
static const char *const kKvNames[]       = { "f16", "q8_0", "q4_0" };
static const char *const kKvLabels[]      = { "FP16", "Q8_0", "Q4_0" };
static const int         kIdleVals[]      = { 0, 60, 180, 300, 600 };
static const char *const kIdleLabels[]    = { "Never", "1 min", "3 min", "5 min", "10 min" };
static const int         kMaxRecVals[]    = { 60, 180, 300, 600, 1800 };
static const char *const kMaxRecLabels[]  = { "1 min", "3 min", "5 min", "10 min", "30 min" };
static const char *const kLangCodes[]     = { "en", "tr", "de", "fr", "es", "it", "pt", "ja", "ko", "zh" };
static const char *const kLangLabels[]    = { "EN", "TR", "DE", "FR", "ES", "IT", "PT", "JA", "KO", "ZH" };
static const char *const kTransCodes[]    = { "auto", "en", "tr", "de", "fr", "es", "it", "pt", "ja", "ko", "zh" };
static const char *const kTransLabels[]   = { "Auto", "EN", "TR", "DE", "FR", "ES", "IT", "PT", "JA", "KO", "ZH" };
static const char *const kTierLabels[]       = { "Gemma 4 E4B", "Gemma 4 E2B", "E2B · CPU", "Remote Server" };
static const char *const kRmModLabels[]      = { "Keep", "Delete Cached" };
static const char *const kCodecNames[]       = { "auto", "pcm16", "opus" };
static const char *const kCodecLabels[]      = { "Auto", "PCM16", "Opus" };
static const char *const kPairHostLabels[]   = {
    "Copy Link", "Copy Secret Key", "Copy Host Key", "Switch IP", "Rotate Secret", "Toggle Host"
};
static const char *const kPairRemoteLabels[] = { "Paste & Pair", "Test Link", "Disconnect" };
static const char *const kMtgCapNames[]      = { "dual", "system" };
static const char *const kMtgCapLabels[]     = { "Dual", "System Only" };
static const char *const kMtgStoreLabels[]   = { "Text Only", "Opus Archive" };
static const char *const kMtgTplNames[]      = { "general", "engineering", "standup", "one_on_one", "client", "lecture" };
static const char *const kMtgTplLabels[]     = { "General", "Engineering", "Standup", "1-on-1", "Client", "Lecture" };
static const char *const kMtgSubNames[]      = { "off", "original", "translate" };
static const char *const kMtgSubLabels[]     = { "Off", "Original", "Translate" };
static const char *const kAgSafetyNames[]   = { "strict", "balanced", "auto" };
static const char *const kAgSafetyLabels[]  = { "Strict", "Balanced", "Auto" };
static const int         kAgStepVals[]      = { 10, 20, 40, 80, 0 };
static const char *const kAgStepLabels[]    = { "10 steps", "20 steps", "40 steps", "80 steps", "Unlimited" };
static const char *const kAgResetLabels[]   = { "Keep", "Reset Graph" };
static const char *const kLlmProvNames[]    = { "local", "openai", "remote" };
static const char *const kLlmProvLabels[]   = { "Local", "OpenAI API", "Remote PC" };
static const int         kLlmCtxVals[]      = { 2048, 4096, 8192, 16384, 32768 };
static const char *const kLlmCtxLabels[]    = { "2K", "4K", "8K", "16K", "32K" };
static const int         kLlmThrVals[]      = { 0, 4, 8, 12, 16 };
static const char *const kLlmThrLabels[]    = { "Auto", "4", "8", "12", "16" };
static const char *const kTtsVoiceNames[]   = { "F1", "F2", "F3", "M1", "M2" };
static const char *const kTtsVoiceLabels[]  = { "F1 · Rosie", "F2 · Aria", "F3 · Nova", "M1 · Atlas", "M2 · Leo" };
static const int         kTtsStepVals[]     = { 3, 5, 8 };
static const char *const kTtsStepLabels[]   = { "Fast (3)", "Crisp (5)", "Studio (8)" };
static const int         kRamVals[]       = { 0, 10, 20, 50, 100, 250, 500, 1000 };
static const char *const kRamLabels[]     = { "Off", "10", "20", "50", "100", "250", "500", "1000" };
static const int         kDiskVals[]      = { 0, 50, 100, 250, 500, 1000, 5000, 50000 };
static const char *const kDiskLabels[]    = { "Off", "50", "100", "250", "500", "1000", "5000", "50k" };

static const int         kIdleLockVals[]     = { 0, 5, 10, 30, 60 };
static const char *const kIdleLockLabels[]   = { "Off", "5m", "10m", "30m", "60m" };

static const RosieRole   kProfRoleVals[]     = { ROSIE_ROLE_OWNER, ROSIE_ROLE_TRUSTED, ROSIE_ROLE_CONTACT, ROSIE_ROLE_SANDBOX };
static const char *const kProfRoleLabels[]   = { "Owner", "Trusted", "Contact", "Sandbox" };
static const char *const kProfLangCodes[]    = { "", "en", "tr", "de", "fr", "es" };
static const char *const kProfLangLabels[]   = { "Auto", "EN", "TR", "DE", "FR", "ES" };
static const char *const kProfVoiceCodes[]   = { "", "F1", "F2", "F3", "M1", "M2" };
static const char *const kProfVoiceLabels[]  = { "Default", "F1", "F2", "F3", "M1", "M2" };

static const int         kIotPortVals[]      = { 1883, 8883 };
static const char *const kIotPortLabels[]    = { "1883", "8883" };
static const char *const kIotSecretLabels[]  = { "Keep", "Paste Clip", "Clear" };
static const char *const kPqPinLabels[]      = { "Copy PIN", "Rotate PIN", "Clear PIN" };

typedef enum {
    CLIP_PASTE_PAIR_REMOTE = 0,
    CLIP_PASTE_IOT_MQTT_HOST,
    CLIP_PASTE_IOT_MQTT_PASS,
    CLIP_PASTE_IOT_HA_URL,
    CLIP_PASTE_IOT_HA_TOKEN,
    CLIP_PASTE_PROF_RENAME,
    CLIP_PASTE_PROF_AGENT_PROMPT
} ClipPasteMode;

typedef struct {
    char            *config_path;
    VoxConfig        cfg;
    VoxTheme         theme;
    VoxPaths         paths;
    RosieHwInfo      hw;
    char            *active_lang;

    GtkApplication  *app;
    GtkWidget       *win;
    GtkWidget       *overlay;
    GtkWidget       *bg_area;
    GtkWidget       *wrapper;
    GtkWidget       *rail_pill;
    GtkWidget       *rail_area;
    GtkCssProvider  *css_provider;
    cairo_surface_t *mist_surf;
    cairo_surface_t *aura_mask;  /* cached 64x64 A8 radial aura mask (zero per-frame gradient math!) */
    uint8_t         *glow_rgba;  /* 320x80 premultiplied BGRA -> Vulkan GPU bilinear upscale @ 144 Hz! */
    CachedMask       text_cache[TEXT_CACHE_CAP];
    int              text_cache_count;

    /* Clean 2-mode + 2-scope state (ZERO 3-row stack!):
     *  - scope == 0       : Rosie UX (7 tabs: HUD · Voice · Dictation · Wake · Agent · Meeting · Keys)
     *  - scope == 1       : System Engine (5 tabs: Models · Compute · Engines · Signal · Network)
     *  - editing == false : Browse Mode (focus_rail: true = ←/→ moves categories, false = ←/→ moves options)
     *  - editing == true  : Edit Mode (pill ITSELF morphs into live adjuster + contextual visual preview!)
     */
    int              scope;
    int              scope_cat[2];
    double           scope_btn_x0;
    bool             focus_rail;
    bool             editing;
    bool             closing;
    int              cat_idx;
    int              prev_cat_idx;
    double           prev_opt_val;
    int              cat_swap_dir; /* -1 or +1 directional glide when switching categories */
    int              opt_idx[SET_CAT_COUNT];
    int              last_edge_margin;
    int              last_pill_req_w;
    double           cat_slot_cx[SET_CAT_COUNT]; /* exact proportional centers for click hit-testing */
    double           opt_slot_cx[SET_MAX_OPTS];  /* exact option centers for Browse click hit-testing */
    int              opt_slot_cnt;
    double           opt_slot_y;

    /* Dynamic model-agnostic scanners (zero hardcoded parameter labels or fixed model lists!) */
    char             main_model_ids[SET_MAX_SCAN_VLMS][256];
    char             main_model_labels[SET_MAX_SCAN_VLMS][64];
    char             main_model_badges[SET_MAX_SCAN_VLMS][36];
    char             main_model_subs[SET_MAX_SCAN_VLMS][96];
    int              main_model_count;
    char             vlm_names[SET_MAX_SCAN_VLMS][128];
    char             vlm_labels[SET_MAX_SCAN_VLMS][64];
    int              vlm_count;
    char             tts_engine_names[SET_MAX_SCAN_VOICES][64];
    char             tts_engine_labels[SET_MAX_SCAN_VOICES][48];
    int              tts_engine_count;
    char             tts_voice_names[SET_MAX_SCAN_VOICES][32];
    char             tts_voice_labels[SET_MAX_SCAN_VOICES][48];
    int              tts_voice_count;

    /* Reusable Floating Optical-Blur List (`src/ui_list.{h,c}`) for Models, TTS, Voices & Skills */
    VoxDockRenderer *list_dock;
    RosieBlurList    blur_list;
    OptId            blur_list_opt;

    /* Semantic Markdown Skills store (Milestone 15, inside Rosie -> Agent) */
    RosieSkillStore *skills_store;
    char             skills_dir[512];
    char             skill_labels[ROSIE_SKILLS_MAX + 1][96];
    int              skill_sel_idx;

    /* Single-slot debounced TTS & SFX preview state (prevents overlapping voices & clicks!) */
    GPid             tts_preview_pid;
    guint            tts_preview_timer_id;
    char             tts_preview_text[160];
    char             tts_preview_voice[48];
    int64_t          last_sfx_preview_us;

    /* Real-time Custom Theme Studio (3 HSL color stops + live PipeWire voice preview!) */
    bool             custom_studio;
    int              custom_stop;      /* 0 = Start, 1 = Mid, 2 = Glow */
    int              custom_row;       /* 0 = Hue, 1 = Sat, 2 = Light, 3 = Color Orbs */
    double           custom_h[3];      /* 0..360 deg */
    double           custom_s[3];      /* 0..1 */
    double           custom_l[3];      /* 0.20..0.85 */
    bool             custom_dirty;
    double           custom_save_at;

    /* Interactive Voice-Mapping Tuner inside HUD -> Captions (0=Style, 1=Min, 2=Max, 3=Curve) */
    int              cap_row;
    bool             cap_dirty;
    double           cap_save_at;

    /* Transient status message & interactive QR/Paste pairing studio state */
    char             net_action_msg[128];
    RosieQr          pair_qr;
    bool             pair_qr_valid;
    char             pair_uri[512];
    char             pair_ip[64];
    char             pair_fp[65];

    /* Secret developer debug unlock (`Ctrl+Shift+D` inside Settings; invisible to outsiders!) */
    bool                  debug_unlocked;
    RosieMascotEngine     debug_mascot;
    RosieMascotPose       debug_mascot_pose;
    GMutex                mascot_mu;
    RosieMascotAudioFrame mascot_af;
    int64_t               mascot_af_us;
    int              pair_host_idx;
    bool             pair_use_lan; /* false = auto Tailscale (if active) else LAN; true = force LAN */
    int              pair_remote_idx;
    bool             sc_rctrl;
    bool             sc_ralt;
    bool             sc_rshift;
    GMutex           probe_mu;
    bool             probe_inflight;
    char             probe_status[160];
    bool             probe_dirty;
    GThread         *probe_thread;          /* joined on teardown (never detached) */
    GThread         *models_thread;         /* off-UI-thread disk scan & removal */
    bool             models_busy;
    bool             models_valid;
    int              models_cnt;
    uint64_t         models_bytes;
    int64_t          models_scan_us;
    char             models_msg[128];
    GCancellable    *cancellable;           /* cancels async clipboard reads on teardown */
    atomic_bool      shutting_down;
    atomic_int       audio_gain_milli;      /* atomic audio_gain*1000 for RT PipeWire cb */
    atomic_bool      mascot_analyze_active; /* atomic debug_unlocked || debug_mascot_hud != OFF */
    bool             needs_redraw;

    /* 144 Hz overdamped springs */
    guint            tick_id;
    gint64           last_frame_us;
    double           anim_time;
    VoxSpring        enter_spring;
    VoxSpring        cat_glow[SET_CAT_COUNT]; /* per-category in-place fade-in/out (NO X-axis jumping!) */
    VoxSpring        cat_lens;                /* silky macOS Dock magnification wave */
    VoxSpring        cat_swap_spring;         /* 0..1 smooth cross-glide + blur when switching categories */
    VoxSpring        focus_spring;            /* 0 = bottom rail focused, 1 = upper options focused */
    VoxSpring        opt_spring;
    VoxSpring        edit_spring;             /* 0 = Browse rail, 1 = Morphed live adjuster inside pill! */
    VoxSpring        custom_studio_spring;    /* 0 = Theme selector, 1 = Real-time HSL Custom Theme Studio! */
    VoxSpring        custom_stop_lens;        /* silky Dock magnification across the 3 glowing color orbs */
    VoxSpring        pill_w_spring;           /* silky even-pixel pill width morph */
    VoxSpring        pill_kick;               /* tactile elastic micro-stretch impulse on step */
    VoxSpring        choice_spring;
    VoxSpring        meter_spring;

    /* Live PipeWire mic stream (opened for Audio dB meters AND live Theme/Glow voice testing!) */
    VoxAudioStream  *mic_stream;
    atomic_int       mic_db_milli;
    double           voice_bars[SET_VOICE_BARS];
    double           voice_bar_accum;

    /* Subtle brief save confirmation */
    char             toast[96];
    double           toast_until;

    /* Game-Style Hub Home <-> Settings Navigation & 144 Hz Morph State (M73) */
    RosieHubNavState hub_nav;
    RosieHubStatus   hub_status;
    VoxSpring        hub_spring; /* 0.0 = Hub Home, 1.0 = Settings */
    VoxSpring        hub_pillar_glow[ROSIE_HUB_PILLAR_COUNT];
    VoxSpring        hub_pillar_lens;
    VoxSpring        hub_act_spring;
    VoxSpring        hub_swap_spring;
    int              hub_prev_pillar;
    double           hub_prev_act_val;
    int              hub_swap_dir;
    bool             hub_focus_rail;
    double           hub_slot_cx[ROSIE_HUB_PILLAR_COUNT];
    double           hub_act_slot_cx[8];
    int              hub_act_slot_cnt;
    double           hub_act_slot_y;

    /* Local Data, Speaker Vault, IoT Config & Bridge Token State */
    char             data_dir[512];
    char             spk_vault_path[512];
    RosieSpeakerVault spk_vault;
    int              spk_sel_idx;
    bool             spk_remove_armed;
    char             iot_path[512];
    RosieIotConfig   iot_cfg;
    int              iot_dev_sel;
    ClipPasteMode    clip_paste_mode;
    int              pq_pin_idx;
    char             bridge_token_path[512];

    /* Live 5s Mic Voice Enrollment inside the morphed pill (tracked joinable worker!) */
    bool             enroll_active;
    bool             enroll_saving;
    bool             enroll_done_pending;
    bool             enroll_result_ok;
    char             enroll_target_name[64];
    RosieRole        enroll_target_role;
    char             enroll_msg[128];
    GMutex           enroll_mu;
    GThread         *enroll_thread;
    float           *enroll_pcm;
    size_t           enroll_pcm_len;
    size_t           enroll_pcm_cap;
    atomic_bool      enroll_capturing;
    atomic_bool      enroll_cancel;

    /* Inline Profile Rename inside the morphed pill (M76) */
    bool             rename_active;
    bool             rename_pristine;
    char             rename_old[64];
    char             rename_buf[64];

    /* Live Smart Home Auto-Discovery background worker (M76) */
    bool             iot_disc_busy;
    bool             iot_disc_done_pending;
    RosieIotConfig   iot_disc_out_cfg;
    char             iot_disc_msg[128];
    GMutex           iot_disc_mu;
    GThread         *iot_disc_thread;
} SettingsApp;

/* Locale-independent TOML float formatting (always uses '.' even under Turkish/European LC_NUMERIC!). */
static void fmt_toml_double(char *buf, size_t cap, const char *fmt, double v) {
    g_ascii_formatd(buf, (gint)cap, fmt, v);
}

static VoxRgb hsl_to_rgb(double h_deg, double s, double l) {
    double h = fmod(h_deg, 360.0);
    if (h < 0.0) h += 360.0;
    s = CLAMP(s, 0.0, 1.0);
    l = CLAMP(l, 0.0, 1.0);

    double c = (1.0 - fabs(2.0 * l - 1.0)) * s;
    double x = c * (1.0 - fabs(fmod(h / 60.0, 2.0) - 1.0));
    double m = l - c * 0.5;
    double r = 0.0, g = 0.0, b = 0.0;
    if      (h <  60.0) { r = c; g = x; b = 0.0; }
    else if (h < 120.0) { r = x; g = c; b = 0.0; }
    else if (h < 180.0) { r = 0.0; g = c; b = x; }
    else if (h < 240.0) { r = 0.0; g = x; b = c; }
    else if (h < 300.0) { r = x; g = 0.0; b = c; }
    else                { r = c; g = 0.0; b = x; }
    return (VoxRgb){ CLAMP(r + m, 0.0, 1.0), CLAMP(g + m, 0.0, 1.0), CLAMP(b + m, 0.0, 1.0) };
}

static void rgb_to_hsl(VoxRgb c, double *out_h, double *out_s, double *out_l) {
    double mx = fmax(c.r, fmax(c.g, c.b));
    double mn = fmin(c.r, fmin(c.g, c.b));
    double d  = mx - mn;
    double l  = (mx + mn) * 0.5;
    double h  = 0.0, s = 0.0;
    if (d > 1e-5) {
        s = d / (1.0 - fabs(2.0 * l - 1.0));
        if      (mx == c.r) h = 60.0 * fmod((c.g - c.b) / d + 6.0, 6.0);
        else if (mx == c.g) h = 60.0 * ((c.b - c.r) / d + 2.0);
        else                h = 60.0 * ((c.r - c.g) / d + 4.0);
    }
    *out_h = h;
    *out_s = CLAMP(s, 0.0, 1.0);
    *out_l = CLAMP(l, 0.20, 0.85);
}

static void rgb_to_hex(VoxRgb c, char out[8]) {
    int r = CLAMP((int)lrint(c.r * 255.0), 0, 255);
    int g = CLAMP((int)lrint(c.g * 255.0), 0, 255);
    int b = CLAMP((int)lrint(c.b * 255.0), 0, 255);
    snprintf(out, 8, "#%02x%02x%02x", r, g, b);
}

static void custom_theme_sync_cfg(SettingsApp *s) {
    s->cfg.palette = VOX_PAL_CUSTOM;
    s->cfg.custom_color_count = 3;
    for (int i = 0; i < 3; i++) {
        VoxRgb rgb = hsl_to_rgb(s->custom_h[i], s->custom_s[i], s->custom_l[i]);
        char hex[8];
        rgb_to_hex(rgb, hex);
        free(s->cfg.custom_colors[i]);
        s->cfg.custom_colors[i] = rosie_strdup(hex);
    }
    const char *lang = (s->active_lang && *s->active_lang) ? s->active_lang : s->cfg.primary_language;
    if (lang && *lang) {
        char *lk = rosie_utf8_tolower(lang);
        rosie_map_set(&s->cfg.lang_themes, lk, rosie_strdup("custom"));
        free(lk);
    }
}

static void custom_theme_flush_save(SettingsApp *s) {
    if (!s->custom_dirty) return;
    s->custom_dirty = false;
    custom_theme_sync_cfg(s);

    char arr[96];
    snprintf(arr, sizeof(arr), "[\"%s\", \"%s\", \"%s\"]",
             s->cfg.custom_colors[0], s->cfg.custom_colors[1], s->cfg.custom_colors[2]);
    rosie_config_write_key(s->config_path, "hud", "palette", "\"custom\"");
    rosie_config_write_key(s->config_path, "hud", "custom_colors", arr);
    const char *lang = (s->active_lang && *s->active_lang) ? s->active_lang : s->cfg.primary_language;
    if (lang && *lang) {
        char *lk = rosie_utf8_tolower(lang);
        rosie_config_write_key(s->config_path, "language.themes", lk, "\"custom\"");
        free(lk);
    }
}

static void custom_theme_seed_from_active(SettingsApp *s) {
    VoxRgb cols[3];
    vox_render_resolve_palette_for_lang(&s->cfg, &s->theme, s->active_lang, cols);
    for (int i = 0; i < 3; i++) {
        rgb_to_hsl(cols[i], &s->custom_h[i], &s->custom_s[i], &s->custom_l[i]);
    }
}

static void custom_theme_enter(SettingsApp *s) {
    /* If user already selected "Custom" and has saved colors, load those; otherwise fork active palette! */
    if (s->cfg.palette == VOX_PAL_CUSTOM && s->cfg.custom_color_count >= 3) {
        for (int i = 0; i < 3; i++) {
            VoxRgb rgb = { 0.24, 0.52, 1.0 };
            vox_rgb_parse_hex(s->cfg.custom_colors[i], &rgb);
            rgb_to_hsl(rgb, &s->custom_h[i], &s->custom_s[i], &s->custom_l[i]);
        }
    } else {
        custom_theme_seed_from_active(s);
    }
    s->custom_studio = true;
    s->custom_stop   = 0;
    s->custom_row    = 0; /* start immediately on Hue rainbow bar! */
    vox_spring_reset(&s->custom_stop_lens, 0.0);
    custom_theme_sync_cfg(s);
    s->custom_dirty   = true;
    s->custom_save_at = s->anim_time + 0.18;
}

static void draw_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    double max_r = fmin(w, h) * 0.5;
    if (r > max_r) r = max_r;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r,     r, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0,         M_PI * 0.5);
    cairo_arc(cr, x + r,     y + h - r, r, M_PI * 0.5,  M_PI);
    cairo_arc(cr, x + r,     y + r,     r, M_PI,        M_PI * 1.5);
    cairo_close_path(cr);
}

static bool settings_places_above(const SettingsApp *s) {
    VoxPosition pos = s->cfg.position;
    return !(pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT);
}

static int scope_cat_start(int scope) {
    return (scope == 1) ? SET_ROSIE_CATS : 0;
}

static int scope_cat_count(int scope) {
    return (scope == 1) ? SET_SYSTEM_CATS : SET_ROSIE_CATS;
}

static double scope_browse_pill_w(int scope) {
    return (scope == 1) ? SET_PILL_BROWSE_W_SYSTEM : SET_PILL_BROWSE_W_ROSIE;
}

/* Single-slot debounced TTS & SFX preview engine:
 *  - Rapidly scrolling speakers or sliders cancels any pending timer AND sends SIGTERM
 *    to the previous `rosie speak` child so two voices NEVER talk over each other!
 */
static void on_tts_preview_exited(GPid pid, gint status, gpointer ud) {
    (void)status;
    SettingsApp *s = (SettingsApp *)ud;
    if (s && s->tts_preview_pid == pid) {
        s->tts_preview_pid = 0;
    }
    g_spawn_close_pid(pid);
}

static void settings_cancel_tts_preview(SettingsApp *s) {
    if (!s) return;
    if (s->tts_preview_timer_id) {
        g_source_remove(s->tts_preview_timer_id);
        s->tts_preview_timer_id = 0;
    }
    if (s->tts_preview_pid > 0) {
        kill((pid_t)s->tts_preview_pid, SIGTERM);
        s->tts_preview_pid = 0;
    }
}

static gboolean on_tts_preview_fire(gpointer ud) {
    SettingsApp *s = (SettingsApp *)ud;
    s->tts_preview_timer_id = 0;
    if (s->closing || !s->cfg.tts_enabled) return G_SOURCE_REMOVE;

    if (s->tts_preview_pid > 0) {
        kill((pid_t)s->tts_preview_pid, SIGTERM);
        s->tts_preview_pid = 0;
    }

    char *argv[] = {
        "rosie", "speak",
        s->tts_preview_text[0] ? s->tts_preview_text : "Hi, I am Rosie.",
        s->tts_preview_voice[0] ? s->tts_preview_voice : "F1",
        NULL
    };
    GPid pid = 0;
    if (g_spawn_async(NULL, argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD |
                      G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &pid, NULL) && pid > 0) {
        s->tts_preview_pid = pid;
        g_child_watch_add(pid, on_tts_preview_exited, s);
    }
    return G_SOURCE_REMOVE;
}

static void settings_schedule_tts_preview(SettingsApp *s, const char *text,
                                          const char *voice, guint delay_ms) {
    if (!s || !s->cfg.tts_enabled) return;
    settings_cancel_tts_preview(s);
    rosie_strlcpy(s->tts_preview_text, text ? text : "Hi, I am Rosie.", sizeof(s->tts_preview_text));
    rosie_strlcpy(s->tts_preview_voice, (voice && *voice) ? voice : "F1", sizeof(s->tts_preview_voice));
    s->tts_preview_timer_id = g_timeout_add(delay_ms, on_tts_preview_fire, s);
}

static void settings_play_sfx_throttled(SettingsApp *s, RosieSfxKind kind, double vol) {
    if (!s) return;
    int64_t now = g_get_monotonic_time();
    if (s->last_sfx_preview_us > 0 && (now - s->last_sfx_preview_us) < 140000) return;
    s->last_sfx_preview_us = now;
    rosie_synth_play(kind, vol);
}

/* Format a GGUF filename into a crisp, parameter-agnostic display label (e.g. "UI-Venus-1.5-8B"). */
static void settings_pretty_vlm_label(const char *fname, char *out, size_t cap) {
    const char *base = strrchr(fname, '/');
    base = base ? base + 1 : fname;
    rosie_strlcpy(out, base, cap);

    /* Strip trailing .gguf and quantization suffixes (e.g. .Q4_K_M, -Q4_K_M, -Instruct) cleanly. */
    char *dot = strstr(out, ".gguf");
    if (dot) *dot = '\0';
    static const char *const kStrip[] = {
        ".Q4_K_M", "-Q4_K_M", ".Q4_K_S", "-Q4_K_S", ".Q5_K_M", "-Q5_K_M",
        ".Q6_K",   "-Q6_K",   ".Q8_0",   "-Q8_0",   "-Instruct", ".Instruct"
    };
    for (size_t i = 0; i < sizeof(kStrip) / sizeof(kStrip[0]); i++) {
        char *p = strstr(out, kStrip[i]);
        if (p && p > out + 3) *p = '\0';
    }
}

static bool dir_has_companion_mmproj(const char *dir, const char *model_fname) {
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return false;
    g_autofree char *ml = g_ascii_strdown(model_fname, -1);
    size_t plen = 0;
    while (ml[plen] && ml[plen] != '.' && ml[plen] != '-' && plen < 12) plen++;
    if (plen < 3) plen = MIN(strlen(ml), (size_t)6);

    bool found = false;
    const char *ent;
    while ((ent = g_dir_read_name(d)) != NULL) {
        if (!g_str_has_suffix(ent, ".gguf")) continue;
        g_autofree char *el = g_ascii_strdown(ent, -1);
        if (!strstr(el, "mmproj")) continue;
        if (plen > 0 && strncmp(el, ml, plen) == 0) { found = true; break; }
        if (plen > 0 && strstr(el, ml))            { found = true; break; }
        /* Also handle mmproj-<ModelName>... naming */
        char prefix[16] = "";
        memcpy(prefix, ml, plen);
        prefix[plen] = '\0';
        if (strstr(el, prefix)) { found = true; break; }
    }
    g_dir_close(d);
    return found;
}

static void settings_add_vlm_candidate(SettingsApp *s, const char *name, const char *label) {
    if (!s || !name || !*name || s->vlm_count >= SET_MAX_SCAN_VLMS) return;
    for (int i = 0; i < s->vlm_count; i++) {
        if (rosie_str_ieq(s->vlm_names[i], name)) return;
    }
    int idx = s->vlm_count++;
    rosie_strlcpy(s->vlm_names[idx], name, sizeof(s->vlm_names[idx]));
    if (label && *label) {
        rosie_strlcpy(s->vlm_labels[idx], label, sizeof(s->vlm_labels[idx]));
    } else {
        settings_pretty_vlm_label(name, s->vlm_labels[idx], sizeof(s->vlm_labels[idx]));
    }
}

static void settings_scan_vlm_dir(SettingsApp *s, const char *dir) {
    if (!dir || !*dir) return;
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return;
    const char *ent;
    while ((ent = g_dir_read_name(d)) != NULL) {
        if (!g_str_has_suffix(ent, ".gguf")) continue;
        g_autofree char *el = g_ascii_strdown(ent, -1);
        if (strstr(el, "mmproj") || strstr(el, "whisper") || strstr(el, "draft")) continue;
        if (!dir_has_companion_mmproj(dir, ent)) continue;
        settings_add_vlm_candidate(s, ent, NULL);
    }
    g_dir_close(d);
}

static void settings_add_main_model(SettingsApp *s, const char *id, const char *label,
                                    const char *badge, const char *sub) {
    if (!s || !id || !*id || s->main_model_count >= SET_MAX_SCAN_VLMS) return;
    for (int i = 0; i < s->main_model_count; i++) {
        if (rosie_str_ieq(s->main_model_ids[i], id)) return;
    }
    int idx = s->main_model_count++;
    rosie_strlcpy(s->main_model_ids[idx], id, sizeof(s->main_model_ids[idx]));
    rosie_strlcpy(s->main_model_labels[idx], (label && *label) ? label : id, sizeof(s->main_model_labels[idx]));
    rosie_strlcpy(s->main_model_badges[idx], badge ? badge : "", sizeof(s->main_model_badges[idx]));
    rosie_strlcpy(s->main_model_subs[idx], sub ? sub : "", sizeof(s->main_model_subs[idx]));
}

static void settings_scan_main_models_dir(SettingsApp *s, const char *dir) {
    if (!dir || !*dir) return;
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return;
    const char *ent;
    while ((ent = g_dir_read_name(d)) != NULL) {
        if (!g_str_has_suffix(ent, ".gguf")) continue;
        g_autofree char *el = g_ascii_strdown(ent, -1);
        if (strstr(el, "mmproj") || strstr(el, "whisper") || strstr(el, "draft") || strstr(el, "mtp-")) continue;
        g_autofree char *full = g_build_filename(dir, ent, NULL);
        char lbl[64];
        settings_pretty_vlm_label(ent, lbl, sizeof(lbl));
        bool has_mm = dir_has_companion_mmproj(dir, ent);
        bool is_g4  = (strstr(el, "gemma4") != NULL || strstr(el, "gemma-4") != NULL);
        const char *badge = is_g4 ? "Audio · Vision" : (has_mm ? "Vision · GPU" : "Text · GPU");
        settings_add_main_model(s, full, lbl, badge, "Local GGUF · FlashAttn Auto");
    }
    g_dir_close(d);
}

static void settings_scan_main_models(SettingsApp *s) {
    s->main_model_count = 0;
    settings_add_main_model(s, "gemma4:e4b",     "Gemma 4 E4B",   "Audio · Vision", "~5.3 GB VRAM · FlashAttn + MTP");
    settings_add_main_model(s, "gemma4:e2b",     "Gemma 4 E2B",   "Audio · Vision", "~3.3 GB VRAM · Fast local");
    settings_add_main_model(s, "gemma4:e2b-cpu", "Gemma 4 · CPU", "0 GB VRAM",      "Pure CPU fallback");
    settings_add_main_model(s, "remote",         "Remote Server", "0 GB VRAM",      "Stream to paired desktop over TLS 1.3");

    const char *env_dir = g_getenv("ROSIE_MODELS_DIR");
    if (env_dir && *env_dir) settings_scan_main_models_dir(s, env_dir);
    const char *home = g_get_home_dir();
    if (home && *home) {
        g_autofree char *ldir = g_build_filename(home, ".local", "share", "rosie", "models", NULL);
        settings_scan_main_models_dir(s, ldir);
    }
    settings_scan_main_models_dir(s, "/mnt/cachy_storage/rosie-models");

    if (s->cfg.llm_model && *s->cfg.llm_model &&
        !rosie_str_ieq(s->cfg.llm_model, "gemma4:e4b") &&
        !rosie_str_ieq(s->cfg.llm_model, "gemma4:e2b")) {
        char lbl[64];
        settings_pretty_vlm_label(s->cfg.llm_model, lbl, sizeof(lbl));
        settings_add_main_model(s, s->cfg.llm_model, lbl, "Custom", "Configured in config.toml");
    }
}

static void settings_scan_vlms(SettingsApp *s) {
    s->vlm_count = 0;
    settings_add_vlm_candidate(s, "auto", "Auto");
    settings_add_vlm_candidate(s, "off",  "Off");

    const char *env_dir = g_getenv("ROSIE_MODELS_DIR");
    if (env_dir && *env_dir) settings_scan_vlm_dir(s, env_dir);

    const char *home = g_get_home_dir();
    if (home && *home) {
        g_autofree char *local_dir = g_build_filename(home, ".local", "share", "rosie", "models", NULL);
        settings_scan_vlm_dir(s, local_dir);
    }
    settings_scan_vlm_dir(s, "/mnt/cachy_storage/rosie-models");

    /* Preserve any user-configured custom model path/name even if located outside standard dirs. */
    if (s->cfg.agent_vision_model && *s->cfg.agent_vision_model &&
        !rosie_str_ieq(s->cfg.agent_vision_model, "auto") &&
        !rosie_str_ieq(s->cfg.agent_vision_model, "off")) {
        settings_add_vlm_candidate(s, s->cfg.agent_vision_model, NULL);
    }
}

static void settings_scan_skills(SettingsApp *s) {
    if (!s) return;
    if (!s->skills_store) {
        s->skills_store = (RosieSkillStore *)calloc(1u, sizeof(RosieSkillStore));
        if (!s->skills_store) return;
    }
    if (!s->skills_dir[0]) {
        char *sd = rosie_skills_default_dir();
        if (sd) {
            rosie_strlcpy(s->skills_dir, sd, sizeof(s->skills_dir));
            free(sd);
        }
    }
    rosie_skills_load_dir(s->skills_store, s->skills_dir);
    uint32_t cnt = s->skills_store->count;
    for (uint32_t i = 0; i < cnt; i++) {
        const RosieSkill *sk = &s->skills_store->items[i];
        snprintf(s->skill_labels[i], sizeof(s->skill_labels[i]),
                 "%.20s · %s", sk->name[0] ? sk->name : sk->slug,
                 sk->enabled ? "On" : "Off");
    }
    snprintf(s->skill_labels[cnt], sizeof(s->skill_labels[cnt]), "Open Folder");
    if (s->skill_sel_idx < 0) s->skill_sel_idx = 0;
    if (s->skill_sel_idx > (int)cnt) s->skill_sel_idx = (int)cnt;
}

static void settings_open_folder_async(SettingsApp *s, const char *dir, const char *toast_msg);

static void settings_exec_skill_action(SettingsApp *s) {
    if (!s || !s->skills_store) return;
    int cnt = (int)s->skills_store->count;
    if (s->skill_sel_idx < cnt) {
        const RosieSkill *sk = &s->skills_store->items[s->skill_sel_idx];
        bool next_en = !sk->enabled;
        char nm[64];
        rosie_strlcpy(nm, sk->name[0] ? sk->name : sk->slug, sizeof(nm));
        if (rosie_skills_set_enabled(sk->path, next_en)) {
            settings_scan_skills(s);
            if (s->cfg.audio_sound_effects) {
                settings_play_sfx_throttled(s, next_en ? ROSIE_SFX_START : ROSIE_SFX_HIDE,
                                            s->cfg.audio_sound_volume);
            }
            snprintf(s->toast, sizeof(s->toast), "%s · %s", next_en ? "Enabled" : "Paused", nm);
            s->toast_until = s->anim_time + 1.5;
        }
    } else if (s->skills_dir[0]) {
        settings_open_folder_async(s, s->skills_dir, "Opened skills folder");
    }
}

static void settings_exec_skill_delete(SettingsApp *s) {
    if (!s || !s->skills_store) return;
    int cnt = (int)s->skills_store->count;
    if (s->skill_sel_idx < 0 || s->skill_sel_idx >= cnt) return;
    const RosieSkill *sk = &s->skills_store->items[s->skill_sel_idx];
    char nm[64];
    rosie_strlcpy(nm, sk->name[0] ? sk->name : sk->slug, sizeof(nm));
    if (rosie_skills_delete(sk->path)) {
        settings_scan_skills(s);
        vox_spring_reset(&s->choice_spring, (double)s->skill_sel_idx);
        if (s->cfg.audio_sound_effects) {
            settings_play_sfx_throttled(s, ROSIE_SFX_HIDE, s->cfg.audio_sound_volume);
        }
        snprintf(s->toast, sizeof(s->toast), "Deleted · %s", nm);
        s->toast_until = s->anim_time + 1.6;
    }
}

static void settings_pretty_tts_label(const char *eng, char *out, size_t cap) {
    RosieTtsEngineInfo info;
    if (rosie_tts_engine_probe(eng, &info) && info.name[0]) {
        rosie_strlcpy(out, info.name, cap);
        return;
    }
    if (rosie_str_ieq(eng, "supertonic3")) { rosie_strlcpy(out, "Supertonic-3", cap); return; }
    if (rosie_str_ieq(eng, "chatterbox"))  { rosie_strlcpy(out, "Chatterbox", cap); return; }
    if (rosie_str_ieq(eng, "qwen3-tts"))   { rosie_strlcpy(out, "Qwen3-TTS", cap); return; }
    rosie_strlcpy(out, eng, cap);
    if (out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 'a' + 'A');
}

static void settings_add_tts_engine(SettingsApp *s, const char *name) {
    if (!s || !name || !*name || s->tts_engine_count >= SET_MAX_SCAN_VOICES) return;
    for (int i = 0; i < s->tts_engine_count; i++) {
        if (rosie_str_ieq(s->tts_engine_names[i], name)) return;
    }
    int idx = s->tts_engine_count++;
    rosie_strlcpy(s->tts_engine_names[idx], name, sizeof(s->tts_engine_names[idx]));
    settings_pretty_tts_label(name, s->tts_engine_labels[idx], sizeof(s->tts_engine_labels[idx]));
}

static void settings_scan_tts_engines(SettingsApp *s) {
    s->tts_engine_count = 0;
    char *root = rosie_tts_models_root_dir();
    if (root) {
        GDir *d = g_dir_open(root, 0, NULL);
        if (d) {
            GPtrArray *dirs = g_ptr_array_new_with_free_func(g_free);
            const char *ent;
            while ((ent = g_dir_read_name(d)) != NULL) {
                if (ent[0] == '.') continue;
                g_autofree char *sub = g_build_filename(root, ent, NULL);
                if (!g_file_test(sub, G_FILE_TEST_IS_DIR)) continue;
                g_autofree char *runner = g_build_filename(sub, "run_tts", NULL);
                g_autofree char *sup    = g_build_filename(sub, "onnx", "vocoder.onnx", NULL);
                g_autofree char *man    = g_build_filename(sub, "engine.json", NULL);
                if (g_file_test(runner, G_FILE_TEST_IS_EXECUTABLE) ||
                    g_file_test(sup, G_FILE_TEST_EXISTS) ||
                    g_file_test(man, G_FILE_TEST_EXISTS)) {
                    g_ptr_array_add(dirs, g_strdup(ent));
                }
            }
            g_dir_close(d);
            g_ptr_array_sort(dirs, (GCompareFunc)g_strcmp0);
            for (guint i = 0; i < dirs->len; i++) {
                const char *dn = (const char *)g_ptr_array_index(dirs, i);
                if (rosie_str_ieq(dn, "supertonic3")) settings_add_tts_engine(s, dn);
            }
            for (guint i = 0; i < dirs->len; i++) {
                settings_add_tts_engine(s, (const char *)g_ptr_array_index(dirs, i));
            }
            g_ptr_array_free(dirs, TRUE);
        }
        free(root);
    }
    if (s->tts_engine_count == 0) settings_add_tts_engine(s, "supertonic3");
    if (s->cfg.tts_engine && *s->cfg.tts_engine) settings_add_tts_engine(s, s->cfg.tts_engine);
}

static void settings_add_voice_entry(SettingsApp *s, const char *name, const char *label) {
    if (!s || !name || !*name || s->tts_voice_count >= SET_MAX_SCAN_VOICES) return;
    for (int i = 0; i < s->tts_voice_count; i++) {
        if (rosie_str_ieq(s->tts_voice_names[i], name)) return;
    }
    int idx = s->tts_voice_count++;
    rosie_strlcpy(s->tts_voice_names[idx], name, sizeof(s->tts_voice_names[idx]));
    rosie_strlcpy(s->tts_voice_labels[idx], (label && *label) ? label : name, sizeof(s->tts_voice_labels[idx]));
}

static void settings_scan_voices(SettingsApp *s) {
    s->tts_voice_count = 0;
    const char *eng = (s->cfg.tts_engine && *s->cfg.tts_engine) ? s->cfg.tts_engine : "supertonic3";
    char edir[512] = "";
    if (s->cfg.tts_model_dir && *s->cfg.tts_model_dir && rosie_str_ieq(eng, "supertonic3")) {
        rosie_strlcpy(edir, s->cfg.tts_model_dir, sizeof(edir));
    } else {
        rosie_tts_engine_dir(eng, edir, sizeof(edir));
    }

    if (edir[0]) {
        g_autofree char *vtxt = g_build_filename(edir, "voices.txt", NULL);
        gchar *raw = NULL;
        if (g_file_get_contents(vtxt, &raw, NULL, NULL) && raw) {
            char *cur = raw;
            while (*cur) {
                char *nl = strchr(cur, '\n');
                if (nl) *nl = '\0';
                g_strstrip(cur);
                if (*cur && cur[0] != '#') {
                    char *col = strchr(cur, ':');
                    if (col) {
                        *col = '\0';
                        settings_add_voice_entry(s, g_strstrip(cur), g_strstrip(col + 1));
                    } else {
                        settings_add_voice_entry(s, cur, cur);
                    }
                }
                if (!nl) break;
                cur = nl + 1;
            }
            g_free(raw);
        }

        g_autofree char *wavdir = g_build_filename(edir, "voices", NULL);
        GDir *wd = g_dir_open(wavdir, 0, NULL);
        if (wd) {
            const char *ent;
            while ((ent = g_dir_read_name(wd)) != NULL) {
                if (ent[0] == '.' || !g_str_has_suffix(ent, ".wav")) continue;
                size_t slen = strlen(ent) - 4;
                if (slen == 0 || slen >= 31) continue;
                g_autofree char *vn = g_strndup(ent, slen);
                settings_add_voice_entry(s, vn, vn);
            }
            g_dir_close(wd);
        }
    }

    if (s->tts_voice_count > 0) return;

    g_autofree char *vdir = edir[0] ? g_build_filename(edir, "voice_styles", NULL) : NULL;
    GPtrArray *found = g_ptr_array_new_with_free_func(g_free);
    if (vdir) {
        GDir *d = g_dir_open(vdir, 0, NULL);
        if (d) {
            const char *ent;
            while ((ent = g_dir_read_name(d)) != NULL) {
                if (!g_str_has_suffix(ent, ".json")) continue;
                size_t slen = strlen(ent) - 5;
                if (slen == 0 || slen >= 31) continue;
                g_ptr_array_add(found, g_strndup(ent, slen));
            }
            g_dir_close(d);
        }
    }

    if (found->len > 0) {
        g_ptr_array_sort(found, (GCompareFunc)g_strcmp0);
        for (guint i = 0; i < found->len && s->tts_voice_count < SET_MAX_SCAN_VOICES; i++) {
            const char *vn = (const char *)g_ptr_array_index(found, i);
            const char *pretty = vn;
            for (int k = 0; k < 5; k++) {
                if (rosie_str_ieq(kTtsVoiceNames[k], vn)) { pretty = kTtsVoiceLabels[k]; break; }
            }
            settings_add_voice_entry(s, vn, pretty);
        }
    } else {
        for (int k = 0; k < 5; k++) {
            settings_add_voice_entry(s, kTtsVoiceNames[k], kTtsVoiceLabels[k]);
        }
    }
    g_ptr_array_free(found, TRUE);
}

static bool settings_copy_clipboard_ex(const char *text, bool sensitive);
static void sync_mic_meter(SettingsApp *s);
static void settings_close(SettingsApp *s);

static void settings_show_toast(SettingsApp *s, const char *msg, double secs) {
    if (!s || !msg) return;
    rosie_strlcpy(s->toast, msg, sizeof(s->toast));
    s->toast_until = s->anim_time + secs;
    s->needs_redraw = true;
}

static void settings_send_agent_ipc(SettingsApp *s, const char *cmd) {
    if (!s || !cmd || !*cmd || !s->paths.agent_cmd) return;
    vox_write_atomic(s->paths.agent_cmd, cmd);
}

static void settings_send_meeting_ipc(SettingsApp *s, const char *cmd) {
    if (!s || !cmd || !*cmd || !s->paths.meeting_cmd) return;
    vox_write_atomic(s->paths.meeting_cmd, cmd);
}

static void settings_refresh_hub_status(SettingsApp *s, bool force_audit) {
    if (!s) return;
    if (force_audit) rosie_hub_status_invalidate_cache(&s->hub_status);
    rosie_hub_status_refresh(&s->hub_status, &s->cfg, s->data_dir, s->iot_path);
    rosie_hub_nav_set_meeting_active(&s->hub_nav, s->hub_status.meeting_active);
    s->needs_redraw = true;
}

static void settings_reload_speakers(SettingsApp *s) {
    if (!s) return;
    rosie_spk_vault_clear(&s->spk_vault);
    rosie_spk_vault_init(&s->spk_vault);
    if (s->spk_vault_path[0] && rosie_fs_exists(s->spk_vault_path)) {
        (void)rosie_spk_vault_load(&s->spk_vault, s->spk_vault_path);
    }
    if (s->spk_vault.count == 0u) {
        s->spk_sel_idx = 0;
    } else if (s->spk_sel_idx < 0 || (size_t)s->spk_sel_idx >= s->spk_vault.count) {
        s->spk_sel_idx = 0;
    }
}

static const RosieSpeakerProfile *settings_selected_speaker(const SettingsApp *s) {
    if (!s || s->spk_vault.count == 0u) return NULL;
    int idx = CLAMP(s->spk_sel_idx, 0, (int)s->spk_vault.count - 1);
    return &s->spk_vault.items[idx];
}

static size_t settings_owner_count(const SettingsApp *s) {
    if (!s) return 0u;
    size_t n = 0u;
    for (size_t i = 0u; i < s->spk_vault.count; i++) {
        if (s->spk_vault.items[i].role == ROSIE_ROLE_OWNER) n++;
    }
    return n;
}

static void settings_open_vault_dir(SettingsApp *s, bool shared) {
    if (!s) return;
    char dir[512];
    if (rosie_hub_vault_dir(s->data_dir, shared, dir, sizeof(dir))) {
        settings_open_folder_async(s, dir, shared ? "Opened Shared Vault" : "Opened Private Vault");
    } else {
        settings_show_toast(s, "Could not prepare vault folder", 1.8);
    }
}

static void settings_reconcile_vault_now(SettingsApp *s) {
    if (!s) return;
    RosieAuthzCtx az;
    const char *owner = s->hub_status.owner_name[0] ? s->hub_status.owner_name : "You";
    rosie_authz_ctx_init(&az, owner, ROSIE_ROLE_OWNER, s->data_dir);
    RosieVaultReconcileStats rs = {0};
    uint32_t jobs_done = 0u;
    bool ok = rosie_vault_sync_and_index(rosie_db_shared(), s->data_dir,
                                         s->cfg.vault_encrypt_default, &az, &rs, &jobs_done);
    settings_refresh_hub_status(s, false);
    char msg[128];
    if (ok) {
        snprintf(msg, sizeof(msg), "Vault v%u \xC2\xB7 %u files \xC2\xB7 %u indexed",
                 s->hub_status.db_schema_ver ? s->hub_status.db_schema_ver : ROSIE_DB_SCHEMA_VERSION,
                 s->hub_status.db_vault_files, jobs_done);
    } else {
        rosie_strlcpy(msg, "Vault sync failed", sizeof(msg));
    }
    settings_show_toast(s, msg, 2.4);
}

static void settings_verify_audit_now(SettingsApp *s) {
    if (!s) return;
    settings_refresh_hub_status(s, true);
    char msg[96];
    if (!s->hub_status.audit_present) {
        snprintf(msg, sizeof(msg), "Audit Clean · 0 entries");
    } else if (s->hub_status.audit_ok) {
        snprintf(msg, sizeof(msg), "Audit OK · %zu %s verified",
                 s->hub_status.audit_entries,
                 s->hub_status.audit_entries == 1u ? "entry" : "entries");
    } else {
        snprintf(msg, sizeof(msg), "Audit Alert · mismatch at line %zu",
                 s->hub_status.audit_bad_line);
    }
    settings_show_toast(s, msg, 2.4);
}

static void settings_copy_bridge_token(SettingsApp *s) {
    if (!s) return;
    if (!s->bridge_token_path[0] || !rosie_fs_exists(s->bridge_token_path)) {
        settings_show_toast(s, "Bridge token not generated yet", 2.0);
        return;
    }
    size_t len = 0u;
    char *raw = rosie_fs_read_file(s->bridge_token_path, &len);
    if (!raw || len == 0u) {
        free(raw);
        settings_show_toast(s, "Bridge token file is empty", 2.0);
        return;
    }
    char *trimmed = rosie_str_trim_inplace(raw);
    bool ok = (trimmed && trimmed[0] != '\0') && settings_copy_clipboard_ex(trimmed, true);
    rosie_secure_zero(raw, len);
    free(raw);
    settings_show_toast(s, ok ? "Copied bridge token (--sensitive)" : "Clipboard unavailable", 2.0);
}

static void settings_pq_pin_rotate(SettingsApp *s) {
    if (!s) return;
    static const char kChars[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    uint8_t rnd[8];
    if (!rosie_csprng(rnd, sizeof(rnd))) {
        settings_show_toast(s, "CSPRNG unavailable", 1.8);
        return;
    }
    char pin[10];
    for (int i = 0; i < 4; i++) pin[i]     = kChars[rnd[i] % 32u];
    pin[4] = '-';
    for (int i = 0; i < 4; i++) pin[5 + i] = kChars[rnd[4 + i] % 32u];
    pin[9] = '\0';
    rosie_secure_zero(rnd, sizeof(rnd));

    if (rosie_config_save_server_pq_pin(s->config_path, pin)) {
        free(s->cfg.server_pq_pin);
        s->cfg.server_pq_pin = rosie_strdup(pin);
        (void)settings_copy_clipboard_ex(pin, true);
        char msg[96];
        snprintf(msg, sizeof(msg), "PQ PIN rotated & copied (%s)", pin);
        settings_show_toast(s, msg, 2.4);
    } else {
        settings_show_toast(s, "Failed saving PQ PIN", 1.8);
    }
    rosie_secure_zero(pin, sizeof(pin));
}

static void settings_exec_pq_pin(SettingsApp *s) {
    if (!s) return;
    if (s->pq_pin_idx == 0) {
        if (s->cfg.server_pq_pin && s->cfg.server_pq_pin[0]) {
            bool ok = settings_copy_clipboard_ex(s->cfg.server_pq_pin, true);
            settings_show_toast(s, ok ? "Copied PQ PIN (--sensitive)" : "Clipboard unavailable", 2.0);
        } else {
            settings_show_toast(s, "No PQ PIN set — choose Rotate PIN", 2.0);
        }
    } else if (s->pq_pin_idx == 1) {
        settings_pq_pin_rotate(s);
    } else {
        if (rosie_config_save_server_pq_pin(s->config_path, "")) {
            free(s->cfg.server_pq_pin);
            s->cfg.server_pq_pin = rosie_strdup("");
            settings_show_toast(s, "Cleared persistent PQ PIN", 1.8);
        }
    }
}

static void settings_pick_enroll_target(SettingsApp *s) {
    settings_reload_speakers(s);
    if (settings_owner_count(s) == 0u) {
        rosie_strlcpy(s->enroll_target_name, "You", sizeof(s->enroll_target_name));
        s->enroll_target_role = ROSIE_ROLE_OWNER;
        return;
    }
    s->enroll_target_role = ROSIE_ROLE_CONTACT;
    for (int n = 1; n <= 64; n++) {
        char cand[32];
        snprintf(cand, sizeof(cand), "Guest %d", n);
        if (!rosie_spk_vault_find(&s->spk_vault, cand, NULL)) {
            rosie_strlcpy(s->enroll_target_name, cand, sizeof(s->enroll_target_name));
            return;
        }
    }
    rosie_strlcpy(s->enroll_target_name, "Guest", sizeof(s->enroll_target_name));
}

static gpointer settings_enroll_worker_thread(gpointer arg) {
    SettingsApp *s = (SettingsApp *)arg;
    if (!s) return NULL;

    float *pcm_copy = NULL;
    size_t pcm_len  = 0u;
    char   target_name[64] = "";
    char   vault_path[512] = "";
    RosieRole target_role  = ROSIE_ROLE_CONTACT;

    g_mutex_lock(&s->enroll_mu);
    pcm_len = s->enroll_pcm_len;
    if (pcm_len > 0u && s->enroll_pcm) {
        pcm_copy = (float *)malloc(pcm_len * sizeof(float));
        if (pcm_copy) memcpy(pcm_copy, s->enroll_pcm, pcm_len * sizeof(float));
    }
    rosie_strlcpy(target_name, s->enroll_target_name, sizeof(target_name));
    rosie_strlcpy(vault_path, s->spk_vault_path, sizeof(vault_path));
    target_role = s->enroll_target_role;
    g_mutex_unlock(&s->enroll_mu);

    bool ok = false;
    char msg[128] = "Enrollment cancelled";
    if (!atomic_load(&s->shutting_down) && !atomic_load(&s->enroll_cancel) &&
        pcm_copy && pcm_len >= 16000u && target_name[0] && vault_path[0]) {
        RosieSpeakerEncoder *enc = rosie_spk_encoder_new(NULL);
        RosieSpeakerVault tmp_v;
        rosie_spk_vault_init(&tmp_v);
        if (rosie_fs_exists(vault_path)) {
            (void)rosie_spk_vault_load(&tmp_v, vault_path);
        }
        size_t protos = rosie_spk_enroll_pcm(enc, &tmp_v, target_name, pcm_copy, pcm_len);
        if (protos > 0u) {
            (void)rosie_spk_vault_set_role(&tmp_v, target_name, target_role);
            if (rosie_spk_vault_save(&tmp_v, vault_path)) {
                ok = true;
                snprintf(msg, sizeof(msg), "Enrolled %s (%s · %zu protos)",
                         target_name, rosie_role_name(target_role), protos);
            } else {
                rosie_strlcpy(msg, "Failed saving speakers.json", sizeof(msg));
            }
        } else {
            rosie_strlcpy(msg, "Voice too quiet — speak clearly for 5s", sizeof(msg));
        }
        rosie_spk_vault_clear(&tmp_v);
        rosie_spk_encoder_free(enc);
    }

    if (pcm_copy) {
        rosie_secure_zero(pcm_copy, pcm_len * sizeof(float));
        free(pcm_copy);
    }

    g_mutex_lock(&s->enroll_mu);
    s->enroll_result_ok    = ok;
    rosie_strlcpy(s->enroll_msg, msg, sizeof(s->enroll_msg));
    s->enroll_done_pending = true;
    g_mutex_unlock(&s->enroll_mu);

    g_mutex_lock(&s->probe_mu);
    s->probe_dirty = true;
    g_mutex_unlock(&s->probe_mu);
    return NULL;
}

static void settings_enroll_cancel(SettingsApp *s, bool silent) {
    if (!s || !s->enroll_active) return;
    atomic_store(&s->enroll_cancel, true);
    atomic_store(&s->enroll_capturing, false);
    s->enroll_active = false;
    s->enroll_saving = false;
    sync_mic_meter(s);
    if (!silent) {
        settings_show_toast(s, "Voice enrollment cancelled", 1.5);
        if (s->cfg.audio_sound_effects) {
            settings_play_sfx_throttled(s, ROSIE_SFX_HIDE, s->cfg.audio_sound_volume);
        }
    }
}

static void settings_enroll_start(SettingsApp *s) {
    if (!s || s->closing || atomic_load(&s->shutting_down)) return;
    if (s->enroll_active || s->enroll_saving) return;

    if (s->enroll_thread) {
        GThread *old = s->enroll_thread;
        s->enroll_thread = NULL;
        g_thread_join(old);
    }

    if (!s->enroll_pcm) {
        s->enroll_pcm = (float *)calloc(SET_ENROLL_SAMPLES, sizeof(float));
        if (!s->enroll_pcm) {
            settings_show_toast(s, "Out of memory for enrollment", 1.8);
            return;
        }
        s->enroll_pcm_cap = SET_ENROLL_SAMPLES;
    }

    settings_pick_enroll_target(s);
    g_mutex_lock(&s->enroll_mu);
    s->enroll_pcm_len      = 0u;
    s->enroll_done_pending = false;
    s->enroll_result_ok    = false;
    s->enroll_msg[0]       = '\0';
    g_mutex_unlock(&s->enroll_mu);

    atomic_store(&s->enroll_cancel, false);
    s->enroll_active = true;
    s->enroll_saving = false;
    s->blur_list.active = false;
    rosie_blur_list_close(&s->blur_list);
    atomic_store(&s->enroll_capturing, true);
    sync_mic_meter(s);
    if (!s->mic_stream) {
        atomic_store(&s->enroll_capturing, false);
        s->enroll_active = false;
        settings_show_toast(s, "Microphone unavailable for enrollment", 2.0);
        return;
    }
    if (s->cfg.audio_sound_effects) {
        settings_play_sfx_throttled(s, ROSIE_SFX_START, s->cfg.audio_sound_volume);
    }
    s->needs_redraw = true;
}

static void settings_enroll_begin_encode(SettingsApp *s) {
    if (!s || !s->enroll_active || s->enroll_saving) return;
    atomic_store(&s->enroll_capturing, false);
    s->enroll_saving = true;
    sync_mic_meter(s);

    if (s->enroll_thread) {
        GThread *old = s->enroll_thread;
        s->enroll_thread = NULL;
        g_thread_join(old);
    }
    s->enroll_thread = g_thread_new("rosie-enroll", settings_enroll_worker_thread, s);
    if (!s->enroll_thread) {
        s->enroll_active = false;
        s->enroll_saving = false;
        settings_show_toast(s, "Could not start enrollment worker", 2.0);
    }
    s->needs_redraw = true;
}

static void settings_profile_remove_selected(SettingsApp *s) {
    bool was_armed = s->spk_remove_armed;
    settings_reload_speakers(s);
    const RosieSpeakerProfile *p = settings_selected_speaker(s);
    if (!p) {
        s->spk_remove_armed = false;
        settings_show_toast(s, "No speaker profile selected", 1.8);
        return;
    }
    if (!was_armed) {
        s->spk_remove_armed = true;
        char msg[96];
        snprintf(msg, sizeof(msg), "Press again to remove %.40s", p->name);
        settings_show_toast(s, msg, 2.8);
        return;
    }
    char nm[64];
    rosie_strlcpy(nm, p->name, sizeof(nm));
    s->spk_remove_armed = false;
    if (rosie_spk_vault_delete(&s->spk_vault, nm) &&
        rosie_spk_vault_save(&s->spk_vault, s->spk_vault_path)) {
        settings_reload_speakers(s);
        settings_refresh_hub_status(s, false);
        char msg[96];
        snprintf(msg, sizeof(msg), "Removed · %s", nm);
        settings_show_toast(s, msg, 1.8);
    }
}

static void settings_profile_rename_begin(SettingsApp *s) {
    if (!s || s->closing || atomic_load(&s->shutting_down)) return;
    settings_reload_speakers(s);
    const RosieSpeakerProfile *p = settings_selected_speaker(s);
    if (!p) {
        settings_show_toast(s, "No profile yet — Enroll Voice first", 1.8);
        return;
    }
    rosie_blur_list_close(&s->blur_list);
    s->editing         = false;
    s->rename_active   = true;
    s->rename_pristine = true;
    rosie_strlcpy(s->rename_old, p->name, sizeof(s->rename_old));
    rosie_strlcpy(s->rename_buf, p->name, sizeof(s->rename_buf));
    s->needs_redraw = true;
}

static void settings_profile_rename_commit(SettingsApp *s) {
    if (!s || !s->rename_active) return;
    char trimmed[64];
    rosie_strlcpy(trimmed, s->rename_buf, sizeof(trimmed));
    rosie_str_trim_inplace(trimmed);
    s->rename_active = false;
    if (!trimmed[0]) {
        settings_show_toast(s, "Rename cancelled (empty name)", 1.6);
        return;
    }
    if (strcmp(trimmed, s->rename_old) == 0) {
        settings_show_toast(s, "Profile name unchanged", 1.4);
        return;
    }
    settings_reload_speakers(s);
    if (rosie_spk_vault_rename(&s->spk_vault, s->rename_old, trimmed) &&
        rosie_spk_vault_save(&s->spk_vault, s->spk_vault_path)) {
        settings_reload_speakers(s);
        for (size_t i = 0u; i < s->spk_vault.count; i++) {
            if (rosie_str_ieq(s->spk_vault.items[i].name, trimmed)) {
                s->spk_sel_idx = (int)i;
                break;
            }
        }
        settings_refresh_hub_status(s, false);
        char msg[96];
        snprintf(msg, sizeof(msg), "Renamed -> %.48s", trimmed);
        settings_show_toast(s, msg, 2.0);
        if (s->cfg.audio_sound_effects) {
            settings_play_sfx_throttled(s, ROSIE_SFX_SENT, s->cfg.audio_sound_volume);
        }
    } else {
        settings_show_toast(s, "Rename failed (duplicate or reserved name)", 2.2);
    }
    s->needs_redraw = true;
}

static gpointer settings_iot_discover_worker(gpointer arg) {
    SettingsApp *s = (SettingsApp *)arg;
    if (!s) return NULL;
    RosieIotConfig cfg_copy;
    rosie_iot_config_init(&cfg_copy);
    g_mutex_lock(&s->iot_disc_mu);
    cfg_copy = s->iot_disc_out_cfg;
    g_mutex_unlock(&s->iot_disc_mu);

    char msg[128] = "";
    int found = rosie_iot_discover_live(&cfg_copy, msg, sizeof(msg));
    if (found >= 0) {
        (void)rosie_iot_config_save(s->iot_path, &cfg_copy);
        if (!msg[0]) {
            snprintf(msg, sizeof(msg), "Synced %zu devices", cfg_copy.device_count);
        }
    } else if (!msg[0]) {
        rosie_strlcpy(msg, "No Smart Home broker/API reachable", sizeof(msg));
    }

    g_mutex_lock(&s->iot_disc_mu);
    rosie_iot_config_clear(&s->iot_disc_out_cfg);
    s->iot_disc_out_cfg      = cfg_copy;
    rosie_strlcpy(s->iot_disc_msg, msg, sizeof(s->iot_disc_msg));
    s->iot_disc_done_pending = true;
    g_mutex_unlock(&s->iot_disc_mu);

    g_mutex_lock(&s->probe_mu);
    s->probe_dirty = true;
    g_mutex_unlock(&s->probe_mu);
    return NULL;
}

static void settings_iot_discover_start(SettingsApp *s) {
    if (!s || s->closing || atomic_load(&s->shutting_down)) return;
    if (s->iot_disc_busy) {
        settings_show_toast(s, "Discovery already running…", 1.5);
        return;
    }
    rosie_iot_config_sync_flags(&s->iot_cfg);
    bool can_ha   = s->iot_cfg.ha_enabled && s->iot_cfg.ha_url[0] != '\0';
    bool can_mqtt = s->iot_cfg.mqtt_enabled && s->iot_cfg.mqtt_host[0] != '\0';
    if (!can_ha && !can_mqtt) {
        settings_show_toast(s, "Enable MQTT or Home Asst and paste host/URL first", 2.4);
        return;
    }
    if (s->iot_disc_thread) {
        GThread *old = s->iot_disc_thread;
        s->iot_disc_thread = NULL;
        g_thread_join(old);
    }
    g_mutex_lock(&s->iot_disc_mu);
    rosie_iot_config_clear(&s->iot_disc_out_cfg);
    s->iot_disc_out_cfg      = s->iot_cfg;
    s->iot_disc_done_pending = false;
    s->iot_disc_msg[0]       = '\0';
    g_mutex_unlock(&s->iot_disc_mu);

    s->iot_disc_busy = true;
    s->iot_disc_thread = g_thread_new("rosie-iot-disc", settings_iot_discover_worker, s);
    if (!s->iot_disc_thread) {
        s->iot_disc_busy = false;
        settings_show_toast(s, "Could not start Smart Home discovery", 1.8);
    } else {
        settings_show_toast(s, "Discovering Smart Home devices…", 2.8);
    }
}

static bool opt_uses_blur_list(OptId id) {
    return id == OID_HW_TIER ||
           id == OID_AG_VISION ||
           id == OID_TTS_ENGINE ||
           id == OID_TTS_VOICE ||
           id == OID_AG_SKILLS ||
           id == OID_PROF_MANAGE ||
           id == OID_IOT_DEVICES;
}

static const char *settings_blur_list_pill_title(OptId id) {
    switch (id) {
        case OID_HW_TIER:     return "Main Model";
        case OID_AG_VISION:   return "Visual Model";
        case OID_TTS_ENGINE:  return "TTS Model";
        case OID_TTS_VOICE:   return "Speaker";
        case OID_AG_SKILLS:   return "Skills";
        case OID_PROF_MANAGE: return "Profiles";
        case OID_IOT_DEVICES: return "Devices";
        default:              return "Select";
    }
}

static const SettingOpt *find_opt_by_id(OptId id) {
    for (int c = 0; c < SET_CAT_COUNT; c++) {
        for (int i = 0; i < SET_MAX_OPTS; i++) {
            if (kCategories[c].opts[i].label && kCategories[c].opts[i].id == id) {
                return &kCategories[c].opts[i];
            }
        }
    }
    return NULL;
}

static void settings_open_folder_async(SettingsApp *s, const char *dir, const char *toast_msg) {
    if (!dir || !*dir) return;
    g_mkdir_with_parents(dir, 0755);
    bool ok = rosie_os_open_folder(dir);
    if (ok) {
        if (s && toast_msg) {
            settings_show_toast(s, toast_msg, 1.4);
        }
        if (s) settings_close(s);
    } else if (s) {
        settings_show_toast(s, "No file manager found", 2.0);
    }
}

static int settings_active_main_model_idx(const SettingsApp *s) {
    if (!s || s->main_model_count <= 0) return 0;
    if (s->cfg.remote_enabled) {
        for (int i = 0; i < s->main_model_count; i++) {
            if (rosie_str_ieq(s->main_model_ids[i], "remote")) return i;
        }
    }
    if (!s->cfg.llm_use_gpu || s->cfg.llm_gpu_layers == 0) {
        for (int i = 0; i < s->main_model_count; i++) {
            if (rosie_str_ieq(s->main_model_ids[i], "gemma4:e2b-cpu")) return i;
        }
    }
    const char *cur = (s->cfg.llm_model && *s->cfg.llm_model) ? s->cfg.llm_model : "gemma4:e4b";
    for (int i = 0; i < s->main_model_count; i++) {
        if (rosie_str_ieq(s->main_model_ids[i], cur)) return i;
    }
    return 0;
}

static void settings_populate_blur_list(SettingsApp *s, OptId id, bool preserve_sel) {
    int prev_sel = preserve_sel ? s->blur_list.sel_idx : -1;
    rosie_blur_list_clear(&s->blur_list);
    s->blur_list_opt = id;
    int active_idx = 0;

    if (id == OID_HW_TIER) {
        settings_scan_main_models(s);
        active_idx = settings_active_main_model_idx(s);
        rosie_blur_list_set_chrome(&s->blur_list, "", "+ Open Folder", "");
        for (int i = 0; i < s->main_model_count; i++) {
            bool act = (i == active_idx);
            rosie_blur_list_add(&s->blur_list,
                                s->main_model_ids[i],
                                s->main_model_labels[i],
                                "", "", "",
                                act ? ROSIE_BL_ACTIVE : ROSIE_BL_READY,
                                act);
        }
    } else if (id == OID_AG_VISION) {
        settings_scan_vlms(s);
        const char *vm = (s->cfg.agent_vision_model && *s->cfg.agent_vision_model)
            ? s->cfg.agent_vision_model : (s->cfg.agent_vision_specialist ? "auto" : "off");
        rosie_blur_list_set_chrome(&s->blur_list, "", "+ Open Folder", "");
        for (int i = 0; i < s->vlm_count; i++) {
            bool act = rosie_str_ieq(s->vlm_names[i], vm);
            if (act) active_idx = i;
            bool is_off = rosie_str_ieq(s->vlm_names[i], "off");
            rosie_blur_list_add(&s->blur_list,
                                s->vlm_names[i],
                                s->vlm_labels[i],
                                "", "", "",
                                act ? ROSIE_BL_ACTIVE : (is_off ? ROSIE_BL_MUTED : ROSIE_BL_READY),
                                act);
        }
    } else if (id == OID_TTS_ENGINE) {
        settings_scan_tts_engines(s);
        const char *cur = (s->cfg.tts_engine && *s->cfg.tts_engine) ? s->cfg.tts_engine : "supertonic3";
        rosie_blur_list_set_chrome(&s->blur_list, "", "+ Open Folder", "");
        for (int i = 0; i < s->tts_engine_count; i++) {
            RosieTtsEngineInfo info;
            bool ok = rosie_tts_engine_probe(s->tts_engine_names[i], &info);
            bool act = rosie_str_ieq(s->tts_engine_names[i], cur);
            if (act) active_idx = i;
            rosie_blur_list_add(&s->blur_list,
                                s->tts_engine_names[i],
                                info.name[0] ? info.name : s->tts_engine_labels[i],
                                "", "", "",
                                act ? ROSIE_BL_ACTIVE : (ok ? ROSIE_BL_READY : ROSIE_BL_MUTED),
                                act);
        }
    } else if (id == OID_TTS_VOICE) {
        settings_scan_voices(s);
        const char *cur = (s->cfg.tts_voice && *s->cfg.tts_voice) ? s->cfg.tts_voice : "F1";
        rosie_blur_list_set_chrome(&s->blur_list, "", "+ Open Folder", "");
        for (int i = 0; i < s->tts_voice_count; i++) {
            bool act = rosie_str_ieq(s->tts_voice_names[i], cur);
            if (act) active_idx = i;
            rosie_blur_list_add(&s->blur_list,
                                s->tts_voice_names[i],
                                s->tts_voice_labels[i],
                                "", "", "",
                                act ? ROSIE_BL_ACTIVE : ROSIE_BL_READY,
                                act);
        }
    } else if (id == OID_AG_SKILLS) {
        settings_scan_skills(s);
        uint32_t cnt = s->skills_store ? s->skills_store->count : 0u;
        rosie_blur_list_set_chrome(&s->blur_list, "", "+ Open Folder", "");
        for (uint32_t i = 0; i < cnt; i++) {
            const RosieSkill *sk = &s->skills_store->items[i];
            rosie_blur_list_add(&s->blur_list,
                                sk->path,
                                sk->name[0] ? sk->name : sk->slug,
                                sk->enabled ? "On" : "Off",
                                "", "",
                                sk->enabled ? ROSIE_BL_ACTIVE : ROSIE_BL_MUTED,
                                sk->enabled);
        }
        active_idx = 0;
    } else if (id == OID_PROF_MANAGE) {
        settings_reload_speakers(s);
        rosie_blur_list_set_chrome(&s->blur_list, "Profiles", "+ Enroll Voice",
                                   "Enter select · Del remove");
        for (size_t i = 0u; i < s->spk_vault.count; i++) {
            const RosieSpeakerProfile *p = &s->spk_vault.items[i];
            bool act = ((int)i == s->spk_sel_idx);
            char badge[40];
            snprintf(badge, sizeof(badge), "%s", rosie_role_name(p->role));
            char sub[120];
            snprintf(sub, sizeof(sub), "%s · %s",
                     p->preferred_lang[0] ? p->preferred_lang : "auto",
                     p->tts_voice[0] ? p->tts_voice : "default");
            rosie_blur_list_add(&s->blur_list,
                                p->name, p->name, badge, sub,
                                "Enter Select · Del Remove",
                                act ? ROSIE_BL_ACTIVE : ROSIE_BL_READY,
                                act);
        }
        active_idx = (s->spk_vault.count > 0u) ? CLAMP(s->spk_sel_idx, 0, (int)s->spk_vault.count - 1) : 0;
    } else if (id == OID_IOT_DEVICES) {
        rosie_blur_list_set_chrome(&s->blur_list, "Smart Home Devices", "+ Discover Devices",
                                   "Enter select · Del remove");
        for (size_t i = 0u; i < s->iot_cfg.device_count; i++) {
            const RosieIotDevice *d = &s->iot_cfg.devices[i];
            bool act = ((int)i == s->iot_dev_sel);
            char badge[40];
            snprintf(badge, sizeof(badge), "%s%s%s",
                     d->room[0] ? d->room : "",
                     d->room[0] ? " · " : "",
                     rosie_iot_dev_kind_name(d->kind));
            const char *route = d->ha_entity_id[0] ? d->ha_entity_id : d->mqtt_cmd_topic;
            rosie_blur_list_add(&s->blur_list,
                                d->id,
                                d->name[0] ? d->name : d->id,
                                badge,
                                route ? route : "",
                                "Enter Select · Del Remove",
                                act ? ROSIE_BL_ACTIVE : ROSIE_BL_READY,
                                act);
        }
        active_idx = (s->iot_cfg.device_count > 0u) ? CLAMP(s->iot_dev_sel, 0, (int)s->iot_cfg.device_count - 1) : 0;
    }

    int init_sel = (prev_sel >= 0) ? prev_sel : active_idx;
    if (!preserve_sel) {
        rosie_blur_list_open(&s->blur_list, init_sel);
    } else {
        int tot = s->blur_list.count + (s->blur_list.footer_label[0] ? 1 : 0);
        s->blur_list.sel_idx = (tot > 0) ? CLAMP(init_sel, 0, tot - 1) : 0;
    }
}

static void settings_blur_list_apply_main_model(SettingsApp *s, const char *mid) {
    const char *p = s->config_path;
    if (!mid || !*mid) return;
    if (rosie_str_ieq(mid, "remote")) {
        s->cfg.remote_enabled = true;
        rosie_config_write_key(p, "remote", "enabled", "true");
    } else if (rosie_str_ieq(mid, "gemma4:e2b-cpu")) {
        s->cfg.remote_enabled = false;
        s->cfg.llm_use_gpu    = false;
        s->cfg.llm_gpu_layers = 0;
        free(s->cfg.llm_model);
        s->cfg.llm_model = rosie_strdup("gemma4:e2b");
        rosie_config_write_key(p, "remote", "enabled", "false");
        rosie_config_write_key(p, "llm", "model", "\"gemma4:e2b\"");
        rosie_config_write_key(p, "llm", "use_gpu", "false");
        rosie_config_write_key(p, "llm", "gpu_layers", "0");
    } else {
        s->cfg.remote_enabled = false;
        s->cfg.llm_use_gpu    = true;
        s->cfg.llm_gpu_layers = 99;
        free(s->cfg.llm_model);
        s->cfg.llm_model = rosie_strdup(mid);
        char qm[280];
        snprintf(qm, sizeof(qm), "\"%s\"", mid);
        rosie_config_write_key(p, "remote", "enabled", "false");
        rosie_config_write_key(p, "llm", "model", qm);
        rosie_config_write_key(p, "llm", "use_gpu", "true");
        rosie_config_write_key(p, "llm", "gpu_layers", "99");
    }
}

static const SettingOpt *current_opt(const SettingsApp *s);
static void settings_save_and_apply(SettingsApp *s, const SettingOpt *opt, double raw_val);

static void settings_blur_list_activate(SettingsApp *s, bool secondary_test, bool is_delete) {
    OptId id = s->blur_list_opt;
    if (rosie_blur_list_on_footer(&s->blur_list)) {
        if (is_delete) return;
        const char *home = g_get_home_dir();
        if (id == OID_HW_TIER || id == OID_AG_VISION) {
            if (home && *home) {
                g_autofree char *mdir = g_build_filename(home, ".local", "share", "rosie", "models", NULL);
                settings_open_folder_async(s, mdir, "Opened models folder");
            }
        } else if (id == OID_TTS_ENGINE) {
            char *tdir = rosie_tts_models_root_dir();
            if (tdir) { settings_open_folder_async(s, tdir, "Opened TTS folder"); free(tdir); }
        } else if (id == OID_TTS_VOICE) {
            char edir[512];
            if (rosie_tts_engine_dir(s->cfg.tts_engine, edir, sizeof(edir))) {
                g_autofree char *vdir = g_build_filename(edir, "voices", NULL);
                settings_open_folder_async(s, vdir, "Opened voices folder");
            }
        } else if (id == OID_AG_SKILLS && s->skills_dir[0]) {
            settings_open_folder_async(s, s->skills_dir, "Opened skills folder");
        } else if (id == OID_PROF_MANAGE) {
            rosie_blur_list_close(&s->blur_list);
            s->editing = false;
            settings_enroll_start(s);
        } else if (id == OID_IOT_DEVICES) {
            rosie_blur_list_close(&s->blur_list);
            s->editing = false;
            settings_iot_discover_start(s);
        }
        return;
    }

    int idx = s->blur_list.sel_idx;
    if (idx < 0 || idx >= s->blur_list.count) return;
    const RosieBlurListItem *it = &s->blur_list.items[idx];

    if (id == OID_PROF_MANAGE) {
        if (s->spk_sel_idx != idx) s->spk_remove_armed = false;
        s->spk_sel_idx = idx;
        if (is_delete) {
            settings_profile_remove_selected(s);
            settings_populate_blur_list(s, id, true);
        } else {
            char msg[96];
            snprintf(msg, sizeof(msg), "Active profile · %s", it->title);
            settings_show_toast(s, msg, 1.5);
            settings_populate_blur_list(s, id, true);
        }
        return;
    }

    if (id == OID_IOT_DEVICES) {
        s->iot_dev_sel = idx;
        if (is_delete && (size_t)idx < s->iot_cfg.device_count) {
            for (size_t j = (size_t)idx + 1u; j < s->iot_cfg.device_count; j++) {
                s->iot_cfg.devices[j - 1u] = s->iot_cfg.devices[j];
            }
            s->iot_cfg.device_count--;
            if (s->iot_dev_sel >= (int)s->iot_cfg.device_count && s->iot_dev_sel > 0) s->iot_dev_sel--;
            (void)rosie_iot_config_save(s->iot_path, &s->iot_cfg);
            settings_refresh_hub_status(s, false);
            settings_show_toast(s, "Removed IoT device", 1.5);
            settings_populate_blur_list(s, id, true);
        } else {
            char msg[96];
            snprintf(msg, sizeof(msg), "Selected · %s", it->title);
            settings_show_toast(s, msg, 1.4);
            settings_populate_blur_list(s, id, true);
        }
        return;
    }

    if (id == OID_AG_SKILLS) {
        s->skill_sel_idx = idx;
        if (is_delete) {
            settings_exec_skill_delete(s);
        } else {
            settings_exec_skill_action(s);
        }
        settings_populate_blur_list(s, id, true);
        return;
    }

    if (is_delete) return;

    if (id == OID_HW_TIER) {
        settings_blur_list_apply_main_model(s, it->id);
        if (s->cfg.audio_sound_effects) settings_play_sfx_throttled(s, ROSIE_SFX_START, s->cfg.audio_sound_volume);
        settings_populate_blur_list(s, id, true);
        return;
    }

    if (id == OID_AG_VISION) {
        const SettingOpt *topt = find_opt_by_id(id);
        if (topt) settings_save_and_apply(s, topt, (double)idx);
        if (s->cfg.audio_sound_effects) settings_play_sfx_throttled(s, ROSIE_SFX_START, s->cfg.audio_sound_volume);
        settings_populate_blur_list(s, id, true);
        return;
    }

    if (id == OID_TTS_ENGINE) {
        const SettingOpt *topt = find_opt_by_id(id);
        (void)secondary_test;
        if (topt) settings_save_and_apply(s, topt, (double)idx);
        settings_populate_blur_list(s, id, true);
        return;
    }

    if (id == OID_TTS_VOICE) {
        const SettingOpt *topt = find_opt_by_id(id);
        if (topt) settings_save_and_apply(s, topt, (double)idx);
        settings_populate_blur_list(s, id, true);
        return;
    }
}

static int cat_visible_opt_count(const SettingsApp *s, int cat_idx) {
    if (cat_idx < 0 || cat_idx >= SET_CAT_COUNT) return 0;
    int n = kCategories[cat_idx].opt_count;
    if (cat_idx == 0 && s && s->debug_unlocked) n = 10; /* Hidden HUD -> Mascot · Dev + Mascot Color + CU Radar · Dev */
    return n;
}

static const SettingOpt *current_opt(const SettingsApp *s) {
    const SettingCat *c = &kCategories[s->cat_idx];
    int n  = cat_visible_opt_count(s, s->cat_idx);
    int oi = CLAMP(s->opt_idx[s->cat_idx], 0, n - 1);
    return &c->opts[oi];
}

static void settings_sync_rt_atomics(SettingsApp *s) {
    if (!s) return;
    atomic_store(&s->audio_gain_milli, (int)lrint(CLAMP(s->cfg.audio_gain, 0.1, 10.0) * 1000.0));
    atomic_store(&s->mascot_analyze_active,
                 s->debug_unlocked || (s->cfg.debug_mascot_hud != VOX_MASCOT_HUD_OFF));
}

static void on_mic_meter_pcm(const float *samples, size_t count, void *userdata) {
    SettingsApp *s = (SettingsApp *)userdata;
    if (!s || !samples || count == 0) return;
    double gain = (double)atomic_load(&s->audio_gain_milli) / 1000.0;
    if (gain < 0.1) gain = 1.0;
    double sum = 0.0;
    for (size_t i = 0; i < count; i++) sum += (double)samples[i] * (double)samples[i];
    double rms = sqrt(sum / (double)count);
    double db  = (rms > 1e-6) ? (20.0 * log10(rms * gain)) : -72.0;
    db = CLAMP(db, -72.0, 0.0);
    atomic_store(&s->mic_db_milli, (int)lrint(db * 100.0));

    if (atomic_load(&s->enroll_capturing)) {
        g_mutex_lock(&s->enroll_mu);
        if (s->enroll_pcm && s->enroll_pcm_len < s->enroll_pcm_cap) {
            size_t avail = s->enroll_pcm_cap - s->enroll_pcm_len;
            size_t take  = (count < avail) ? count : avail;
            memcpy(s->enroll_pcm + s->enroll_pcm_len, samples, take * sizeof(float));
            s->enroll_pcm_len += take;
        }
        g_mutex_unlock(&s->enroll_mu);
    }

    if (atomic_load(&s->mascot_analyze_active)) {
        RosieMascotAudioFrame af;
        rosie_mascot_analyze_pcm(samples, count, 16000, gain, &af);
        g_mutex_lock(&s->mascot_mu);
        s->mascot_af    = af;
        s->mascot_af_us = g_get_monotonic_time();
        g_mutex_unlock(&s->mascot_mu);
    }
}

static bool opt_uses_live_mic(const SettingsApp *s) {
    if (s->enroll_active && !s->enroll_saving) return true;
    if (s->hub_nav.screen != ROSIE_HUB_SCREEN_SETTINGS || !s->editing || s->blur_list.active) return false;
    if (s->custom_studio) return true;
    const SettingOpt *opt = current_opt(s);
    return opt->uses_mic_meter ||
           opt->id == OID_THEME ||
           opt->id == OID_GLOW_INTENSITY ||
           opt->id == OID_CAPTIONS ||
           opt->id == OID_DEBUG_MASCOT ||
           opt->id == OID_DEBUG_MASCOT_COLOR ||
           opt->id == OID_PRIMARY_THEME ||
           opt->id == OID_SECONDARY_THEME;
}

static void sync_mic_meter(SettingsApp *s) {
    bool want = opt_uses_live_mic(s);
    if (want && !s->mic_stream) {
        atomic_store(&s->mic_db_milli, -7000);
        memset(s->voice_bars, 0, sizeof(s->voice_bars));
        s->voice_bar_accum = 0.0;
        s->mic_stream = vox_audio_backend()->start(on_mic_meter_pcm, s);
    } else if (!want && s->mic_stream) {
        vox_audio_backend()->stop(s->mic_stream);
        s->mic_stream = NULL;
    }
}

static int find_str_idx(const char *const *arr, int count, const char *val) {
    if (!val) return 0;
    for (int i = 0; i < count; i++) {
        if (rosie_str_ieq(arr[i], val)) return i;
    }
    return 0;
}

static const char *lang_theme_for(const VoxConfig *cfg, const char *lang) {
    if (!cfg || !lang || !*lang) return "rose";
    char *low = rosie_utf8_tolower(lang);
    const char *tn = (const char *)rosie_map_get(&cfg->lang_themes, low);
    free(low);
    return (tn && *tn) ? tn : vox_palette_name(cfg->palette);
}

static int opt_choice_count(const SettingsApp *s, OptId id) {
    switch (id) {
        case OID_POSITION:           return 7;
        case OID_THEME:              return 7;
        case OID_CAPTIONS:           return 3;
        case OID_DEBUG_MASCOT:       return 3;
        case OID_DEBUG_MASCOT_COLOR: return 3;
        case OID_MODEL_STUDIO:       return 2;
        case OID_LLM_PROVIDER:       return 3;
        case OID_HW_TIER:            return (s && s->main_model_count > 0) ? s->main_model_count : 4;
        case OID_LLM_N_CTX:          return 5;
        case OID_LLM_THREADS:        return 5;
        case OID_REMOVE_MODELS:      return 2;
        case OID_CLEANUP_MODE:       return 4;
        case OID_KV_CACHE:           return 3;
        case OID_IDLE_UNLOAD:        return 5;
        case OID_MAX_RECORD:         return 5;
        case OID_PRIMARY_LANG:       return 10;
        case OID_SECONDARY_LANG:     return 10;
        case OID_TRANSLATE_TARGET:   return 11;
        case OID_PRIMARY_THEME:      return 7;
        case OID_SECONDARY_THEME:    return 7;
        case OID_HIST_RAM:        return 8;
        case OID_HIST_DISK:       return 8;
        case OID_MTG_CAPTURE:     return 2;
        case OID_MTG_ARCHIVE:     return 2;
        case OID_MTG_TEMPLATE:    return 6;
        case OID_MTG_SUBTITLES:   return 3;
        case OID_MTG_RUN_SUBS:    return 2;
        case OID_MTG_TRANSCRIBE:  return 2;
        case OID_MTG_VAULT:       return 2;
        case OID_AG_SKILLS:       return (s && s->skills_store) ? ((int)s->skills_store->count + 1) : 1;
        case OID_AG_SAFETY:       return 3;
        case OID_AG_MAX_STEPS:    return 5;
        case OID_AG_VISION:       return (s && s->vlm_count > 0) ? s->vlm_count : 2;
        case OID_AG_RESET_JIT:    return 2;
        case OID_TTS_ENGINE:      return (s && s->tts_engine_count > 0) ? s->tts_engine_count : 1;
        case OID_TTS_VOICE:       return (s && s->tts_voice_count > 0) ? s->tts_voice_count : 5;
        case OID_TTS_STEPS:       return 3;
        case OID_TTS_TEST:        return 2;
        case OID_PAIR_HOST:       return 6;
        case OID_PAIR_REMOTE:     return 3;
        case OID_SRV_PQ_PIN:      return 3;
        case OID_BRIDGE_TOKEN:    return 2;
        case OID_REM_CODEC:       return 3;
        case OID_PRIV_IDLE_LOCK:  return 5;
        case OID_PRIV_PANIC_LOCK: return 2;
        case OID_PRIV_VAULT_PRIV: return 2;
        case OID_PRIV_VAULT_SHARED: return 2;
        case OID_PRIV_VAULT_ENCRYPT: return 2;
        case OID_PRIV_VAULT_RECONCILE: return 2;
        case OID_PRIV_AUDIT_VERIFY: return 2;
        case OID_PROF_MANAGE:     return (s && s->spk_vault.count > 0u) ? (int)s->spk_vault.count : 1;
        case OID_PROF_RENAME:     return 2;
        case OID_PROF_ENROLL:     return 2;
        case OID_PROF_ROLE:       return 4;
        case OID_PROF_LANG:       return 6;
        case OID_PROF_VOICE:      return 6;
        case OID_PROF_AGENT_PROMPT: return 2;
        case OID_PROF_REMOVE:     return 2;
        case OID_IOT_MQTT_ON:     return 2;
        case OID_IOT_MQTT_HOST:   return 2;
        case OID_IOT_MQTT_PORT:   return 2;
        case OID_IOT_MQTT_PASS:   return 3;
        case OID_IOT_HA_ON:       return 2;
        case OID_IOT_HA_URL:      return 2;
        case OID_IOT_HA_TOKEN:    return 3;
        case OID_IOT_DISCOVER:    return 2;
        case OID_IOT_DEVICES:     return (s && s->iot_cfg.device_count > 0u) ? (int)s->iot_cfg.device_count : 1;
        default:                  return 2;
    }
}

static const char *opt_choice_label(const SettingsApp *s, OptId id, int idx) {
    switch (id) {
        case OID_POSITION:           return kPosLabels[CLAMP(idx, 0, 6)];
        case OID_THEME:              return kThemeLabels[CLAMP(idx, 0, 6)];
        case OID_CAPTIONS:           return kCapLabels[CLAMP(idx, 0, 2)];
        case OID_DEBUG_MASCOT:       return kMascotLabels[CLAMP(idx, 0, 2)];
        case OID_DEBUG_MASCOT_COLOR: return kMascotColorLabels[CLAMP(idx, 0, 2)];
        case OID_MODEL_STUDIO:       return idx ? "Open" : "Manage";
        case OID_LLM_PROVIDER:       return kLlmProvLabels[CLAMP(idx, 0, 2)];
        case OID_HW_TIER:
            if (s && s->main_model_count > 0) return s->main_model_labels[CLAMP(idx, 0, s->main_model_count - 1)];
            return kTierLabels[CLAMP(idx, 0, 3)];
        case OID_LLM_N_CTX:          return kLlmCtxLabels[CLAMP(idx, 0, 4)];
        case OID_LLM_THREADS:        return kLlmThrLabels[CLAMP(idx, 0, 4)];
        case OID_REMOVE_MODELS:      return kRmModLabels[CLAMP(idx, 0, 1)];
        case OID_CLEANUP_MODE:       return kCleanupLabels[CLAMP(idx, 0, 3)];
        case OID_KV_CACHE:           return kKvLabels[CLAMP(idx, 0, 2)];
        case OID_IDLE_UNLOAD:        return kIdleLabels[CLAMP(idx, 0, 4)];
        case OID_MAX_RECORD:         return kMaxRecLabels[CLAMP(idx, 0, 4)];
        case OID_PRIMARY_LANG:       return kLangLabels[CLAMP(idx, 0, 9)];
        case OID_SECONDARY_LANG:     return kLangLabels[CLAMP(idx, 0, 9)];
        case OID_TRANSLATE_TARGET:   return kTransLabels[CLAMP(idx, 0, 10)];
        case OID_PRIMARY_THEME:      return kThemeLabels[CLAMP(idx, 0, 6)];
        case OID_SECONDARY_THEME:    return kThemeLabels[CLAMP(idx, 0, 6)];
        case OID_HIST_RAM:        return kRamLabels[CLAMP(idx, 0, 7)];
        case OID_HIST_DISK:       return kDiskLabels[CLAMP(idx, 0, 7)];
        case OID_MTG_CAPTURE:     return kMtgCapLabels[CLAMP(idx, 0, 1)];
        case OID_MTG_ARCHIVE:     return kMtgStoreLabels[CLAMP(idx, 0, 1)];
        case OID_MTG_TEMPLATE:    return kMtgTplLabels[CLAMP(idx, 0, 5)];
        case OID_MTG_SUBTITLES:   return kMtgSubLabels[CLAMP(idx, 0, 2)];
        case OID_AG_SKILLS: {
            int max_i = (s && s->skills_store) ? (int)s->skills_store->count : 0;
            return s ? s->skill_labels[CLAMP(idx, 0, max_i)] : "Open Folder";
        }
        case OID_AG_SAFETY:       return kAgSafetyLabels[CLAMP(idx, 0, 2)];
        case OID_AG_MAX_STEPS:    return kAgStepLabels[CLAMP(idx, 0, 4)];
        case OID_AG_VISION:
            if (s && s->vlm_count > 0) return s->vlm_labels[CLAMP(idx, 0, s->vlm_count - 1)];
            return idx ? "Off" : "Auto";
        case OID_AG_RESET_JIT:    return kAgResetLabels[CLAMP(idx, 0, 1)];
        case OID_TTS_ENGINE:
            if (s && s->tts_engine_count > 0) return s->tts_engine_labels[CLAMP(idx, 0, s->tts_engine_count - 1)];
            return "Supertonic-3";
        case OID_TTS_VOICE:
            if (s && s->tts_voice_count > 0) return s->tts_voice_labels[CLAMP(idx, 0, s->tts_voice_count - 1)];
            return kTtsVoiceLabels[CLAMP(idx, 0, 4)];
        case OID_TTS_STEPS:       return kTtsStepLabels[CLAMP(idx, 0, 2)];
        case OID_PAIR_HOST:       return kPairHostLabels[CLAMP(idx, 0, 5)];
        case OID_PAIR_REMOTE:     return kPairRemoteLabels[CLAMP(idx, 0, 2)];
        case OID_SRV_PQ_PIN:      return kPqPinLabels[CLAMP(idx, 0, 2)];
        case OID_REM_CODEC:       return kCodecLabels[CLAMP(idx, 0, 2)];
        case OID_PRIV_IDLE_LOCK:  return kIdleLockLabels[CLAMP(idx, 0, 4)];
        case OID_PROF_MANAGE:
            if (s && s->spk_vault.count > 0u) {
                return s->spk_vault.items[CLAMP(idx, 0, (int)s->spk_vault.count - 1)].name;
            }
            return "None";
        case OID_PROF_ROLE:       return kProfRoleLabels[CLAMP(idx, 0, 3)];
        case OID_PROF_LANG:       return kProfLangLabels[CLAMP(idx, 0, 5)];
        case OID_PROF_VOICE:      return kProfVoiceLabels[CLAMP(idx, 0, 5)];
        case OID_IOT_MQTT_PORT:   return kIotPortLabels[CLAMP(idx, 0, 1)];
        case OID_IOT_MQTT_PASS:   return kIotSecretLabels[CLAMP(idx, 0, 2)];
        case OID_IOT_HA_TOKEN:    return kIotSecretLabels[CLAMP(idx, 0, 2)];
        case OID_IOT_DEVICES:
            if (s && s->iot_cfg.device_count > 0u) {
                const RosieIotDevice *d = &s->iot_cfg.devices[CLAMP(idx, 0, (int)s->iot_cfg.device_count - 1)];
                return d->name[0] ? d->name : d->id;
            }
            return "0 devices";
        default:                  return idx ? "On" : "Off";
    }
}

static double opt_get_value(const SettingsApp *s, OptId id) {
    const VoxConfig *c = &s->cfg;
    switch (id) {
        case OID_NOISE_GATE:       return c->audio_noise_gate_db;
        case OID_PAUSE_MEDIA:      return c->audio_auto_pause_media ? 1.0 : 0.0;
        case OID_MIC_GAIN:         return c->audio_gain;
        case OID_CEILING_DB:       return c->audio_ceiling_db;
        case OID_PREVIEW_ENABLED:    return c->preview_enabled ? 1.0 : 0.0;
        case OID_PREVIEW_INTERVAL:   return (double)c->preview_interval_ms;
        case OID_SOUND_FX:           return c->audio_sound_effects ? 1.0 : 0.0;
        case OID_SOUND_VOL:          return c->audio_sound_volume;

        case OID_POSITION:           return (double)c->position;
        case OID_THEME:              return (double)find_str_idx(kThemeNames, 7, lang_theme_for(c, s->active_lang));
        case OID_GLOW_INTENSITY:     return c->glow_intensity;
        case OID_CAPTIONS:           return (double)c->preview_expressive;
        case OID_EDGE_MARGIN:        return (double)c->edge_margin_px;
        case OID_SIDE_MARGIN:        return (double)c->side_margin_px;
        case OID_AUTO_HIDE:          return c->auto_hide_secs;
        case OID_DEBUG_MASCOT:       return (double)c->debug_mascot_hud;
        case OID_DEBUG_MASCOT_COLOR: return (double)c->debug_mascot_color;
        case OID_DEBUG_CU_RADAR:     return c->debug_cu_radar ? 1.0 : 0.0;

        case OID_MODEL_STUDIO:     return 0.0;
        case OID_LLM_PROVIDER:
            if (c->remote_enabled) return 2.0;
            return (double)find_str_idx(kLlmProvNames, 3, c->llm_provider);
        case OID_HW_TIER:          return (double)settings_active_main_model_idx(s);
        case OID_LLM_N_CTX: {
            int best = 1;
            for (int i = 0; i < 5; i++) {
                if (abs(kLlmCtxVals[i] - c->llm_n_ctx) < abs(kLlmCtxVals[best] - c->llm_n_ctx)) best = i;
            }
            return (double)best;
        }
        case OID_LLM_THREADS: {
            int best = 0;
            for (int i = 0; i < 5; i++) {
                if (abs(kLlmThrVals[i] - c->llm_threads) < abs(kLlmThrVals[best] - c->llm_threads)) best = i;
            }
            return (double)best;
        }
        case OID_REMOVE_MODELS:    return 0.0;
        case OID_CLEANUP_MODE: {
            for (int i = 0; i < 4; i++) {
                if (kCleanupModes[i] == c->cleanup_mode) return (double)i;
            }
            return 1.0;
        }
        case OID_SPECULATIVE:      return c->llm_speculative ? 1.0 : 0.0;
        case OID_KV_CACHE:         return (double)find_str_idx(kKvNames, 3, c->llm_kv_cache);
        case OID_APP_AWARE:        return c->app_aware ? 1.0 : 0.0;
        case OID_SCREEN_CTX:       return c->llm_screen_context ? 1.0 : 0.0;
        case OID_IDLE_UNLOAD: {
            int v = c->asr_idle_unload_secs > 0 ? c->asr_idle_unload_secs : c->llm_idle_unload_secs;
            int best = 0;
            for (int i = 0; i < 5; i++) {
                if (abs(kIdleVals[i] - v) < abs(kIdleVals[best] - v)) best = i;
            }
            return (double)best;
        }
        case OID_ON_DEMAND:        return c->asr_on_demand_loading ? 1.0 : 0.0;
        case OID_GAME_MODE:        return c->game_mode_enabled ? 1.0 : 0.0;

        case OID_PRIMARY_LANG:     return (double)find_str_idx(kLangCodes, 10, c->primary_language);
        case OID_SECONDARY_LANG:   return (double)find_str_idx(kLangCodes, 10, c->secondary_language);
        case OID_TRANSLATE_TARGET: return (double)find_str_idx(kTransCodes, 11, c->translate_target_lang);
        case OID_PRIMARY_THEME:    return (double)find_str_idx(kThemeNames, 7, lang_theme_for(c, c->primary_language));
        case OID_SECONDARY_THEME:  return (double)find_str_idx(kThemeNames, 7, lang_theme_for(c, c->secondary_language));

        case OID_WAKE_ENABLED:     return c->wake_enabled ? 1.0 : 0.0;
        case OID_WAKE_THRESHOLD:   return c->wake_threshold;
        case OID_WAKE_VERIFY:      return c->wake_verify_audio ? 1.0 : 0.0;
        case OID_WAKE_COOLDOWN:    return (double)c->wake_cooldown_ms;
        case OID_AUTO_STOP:        return c->auto_stop_enabled ? 1.0 : 0.0;
        case OID_SILENCE_MS:       return (double)c->auto_stop_silence_ms;
        case OID_MAX_WAIT_MS:      return (double)c->auto_stop_max_wait_ms;
        case OID_AUTO_STOP_TOGGLE: return c->auto_stop_on_toggle ? 1.0 : 0.0;

        case OID_VOICE_CMDS:       return c->commands_enabled ? 1.0 : 0.0;
        case OID_TRAILING_SEND:    return c->commands_trailing_send ? 1.0 : 0.0;
        case OID_TRAILING_SPACE:   return c->asr_trailing_space ? 1.0 : 0.0;
        case OID_RESTORE_CLIP:     return c->asr_restore_clipboard ? 1.0 : 0.0;
        case OID_MAX_RECORD: {
            int best = 0;
            for (int i = 0; i < 5; i++) {
                if (abs(kMaxRecVals[i] - c->asr_max_duration_secs) < abs(kMaxRecVals[best] - c->asr_max_duration_secs)) best = i;
            }
            return (double)best;
        }
        case OID_DOUBLE_TAP:       return (double)c->double_tap_ms;
        case OID_HIST_RAM: {
            int best = 0;
            for (int i = 0; i < 8; i++) {
                if (abs(kRamVals[i] - c->history_ram_limit) < abs(kRamVals[best] - c->history_ram_limit)) best = i;
            }
            return (double)best;
        }
        case OID_HIST_DISK: {
            if (!c->history_disk_enabled || c->history_disk_limit <= 0) return 0.0;
            int best = 1;
            for (int i = 1; i < 8; i++) {
                if (abs(kDiskVals[i] - c->history_disk_limit) < abs(kDiskVals[best] - c->history_disk_limit)) best = i;
            }
            return (double)best;
        }
        case OID_MTG_CAPTURE:      return (double)c->meeting_capture_mode;
        case OID_MTG_ARCHIVE:      return c->meeting_archive_audio ? 1.0 : 0.0;
        case OID_MTG_TEMPLATE:     return (double)find_str_idx(kMtgTplNames, 6, c->meeting_template);
        case OID_MTG_NUDGE:        return c->meeting_call_nudge ? 1.0 : 0.0;
        case OID_MTG_SUBTITLES:    return (double)c->meeting_subtitles;
        case OID_MTG_DIARIZE:      return c->meeting_diarize ? 1.0 : 0.0;
        case OID_MTG_INDICATOR:    return c->meeting_indicator ? 1.0 : 0.0;
        case OID_MTG_RUN_SUBS:     return 0.0;
        case OID_MTG_TRANSCRIBE:   return 0.0;
        case OID_MTG_VAULT:        return 0.0;
        case OID_AG_ENABLED:       return c->agent_enabled ? 1.0 : 0.0;
        case OID_AG_SKILLS:        return (double)s->skill_sel_idx;
        case OID_AG_SAFETY:        return (double)find_str_idx(kAgSafetyNames, 3, c->agent_safety_tier);
        case OID_AG_MAX_STEPS: {
            if (c->agent_max_steps <= 0) return 4.0; /* Unlimited */
            int best = 1;
            for (int i = 0; i < 4; i++) {
                if (abs(kAgStepVals[i] - c->agent_max_steps) < abs(kAgStepVals[best] - c->agent_max_steps)) best = i;
            }
            return (double)best;
        }
        case OID_AG_OCR:           return c->agent_ocr_enabled ? 1.0 : 0.0;
        case OID_AG_VISION: {
            const char *vm = (c->agent_vision_model && *c->agent_vision_model)
                ? c->agent_vision_model
                : (c->agent_vision_specialist ? "auto" : "off");
            for (int i = 0; i < s->vlm_count; i++) {
                if (rosie_str_ieq(s->vlm_names[i], vm)) return (double)i;
            }
            return c->agent_vision_specialist ? 0.0 : 1.0;
        }
        case OID_AG_UIJIT:         return c->agent_uijit_enabled ? 1.0 : 0.0;
        case OID_AG_WATCH:         return c->agent_watch_notify ? 1.0 : 0.0;
        case OID_AG_RESET_JIT:     return 0.0;
        case OID_TTS_ENABLED:      return c->tts_enabled ? 1.0 : 0.0;
        case OID_TTS_ENGINE: {
            const char *en = (c->tts_engine && *c->tts_engine) ? c->tts_engine : "supertonic3";
            for (int i = 0; i < s->tts_engine_count; i++) {
                if (rosie_str_ieq(s->tts_engine_names[i], en)) return (double)i;
            }
            return 0.0;
        }
        case OID_TTS_VOICE: {
            const char *vn = (c->tts_voice && *c->tts_voice) ? c->tts_voice : "F1";
            for (int i = 0; i < s->tts_voice_count; i++) {
                if (rosie_str_ieq(s->tts_voice_names[i], vn)) return (double)i;
            }
            return 0.0;
        }
        case OID_TTS_SPEED:        return c->tts_speed;
        case OID_TTS_VOL:          return c->tts_volume;
        case OID_TTS_STEPS: {
            int best = 1;
            for (int i = 0; i < 3; i++) {
                if (abs(kTtsStepVals[i] - c->tts_steps) < abs(kTtsStepVals[best] - c->tts_steps)) best = i;
            }
            return (double)best;
        }
        case OID_TTS_ASK:          return c->tts_speak_ask ? 1.0 : 0.0;
        case OID_TTS_NOTIFY:       return c->tts_speak_notify ? 1.0 : 0.0;
        case OID_TTS_AUTO_LISTEN:  return c->tts_auto_listen ? 1.0 : 0.0;
        case OID_TTS_TEST:         return 0.0;
        case OID_SC_MEETING_HUB:
        case OID_SC_MEETING_SUBS:
        case OID_SC_MEETING_FILE:
        case OID_SC_MEETING_VAULT:
        case OID_SC_TRANSLATE:
        case OID_SC_EDIT:
        case OID_SC_HISTORY:
        case OID_SC_SETTINGS:
        case OID_SC_PASTE_LAST:    return 0.0;
        case OID_SRV_ENABLED:      return c->server_enabled ? 1.0 : 0.0;
        case OID_PAIR_HOST:        return (double)CLAMP(s->pair_host_idx, 0, 5);
        case OID_PAIR_REMOTE:      return (double)CLAMP(s->pair_remote_idx, 0, 2);
        case OID_SRV_PQ_PIN:       return (double)CLAMP(s->pq_pin_idx, 0, 2);
        case OID_BRIDGE_TOKEN:     return 0.0;
        case OID_SRV_PORT:         return (double)(c->server_port > 0 ? c->server_port : 7878);
        case OID_REM_CODEC:        return (double)c->remote_codec;
        case OID_SRV_WAKE:         return c->server_allow_wake_from_idle ? 1.0 : 0.0;
        case OID_SRV_GAME_PAUSE:   return c->server_pause_in_game_mode ? 1.0 : 0.0;
        case OID_REM_FALLBACK:     return c->remote_auto_fallback ? 1.0 : 0.0;

        case OID_PRIV_INCOGNITO:   return c->privacy_incognito ? 1.0 : 0.0;
        case OID_PRIV_AUTO_HUSH:   return c->privacy_auto_hush ? 1.0 : 0.0;
        case OID_PRIV_IDLE_LOCK: {
            int best = 2; /* 10 min */
            for (int i = 0; i < 5; i++) {
                if (abs(kIdleLockVals[i] - c->privacy_idle_lock_min) <
                    abs(kIdleLockVals[best] - c->privacy_idle_lock_min)) {
                    best = i;
                }
            }
            return (double)best;
        }
        case OID_PRIV_QUIET_HOURS: return c->privacy_quiet_hours ? 1.0 : 0.0;
        case OID_PRIV_QUIET_START: return (double)CLAMP(c->privacy_quiet_start_hour, 0, 23);
        case OID_PRIV_QUIET_END:   return (double)CLAMP(c->privacy_quiet_end_hour, 0, 23);
        case OID_PRIV_PANIC_LOCK:
        case OID_PRIV_VAULT_PRIV:
        case OID_PRIV_VAULT_SHARED:
        case OID_PRIV_AUDIT_VERIFY: return 0.0;
        case OID_PRIV_VAULT_RECONCILE: return 0.0;
        case OID_PRIV_VAULT_ENCRYPT: return c->vault_encrypt_default ? 1.0 : 0.0;

        case OID_PROF_MANAGE:      return (double)s->spk_sel_idx;
        case OID_PROF_RENAME:      return 0.0;
        case OID_PROF_AGENT_PROMPT: return 0.0;
        case OID_PROF_ENROLL:      return 0.0;
        case OID_PROF_ROLE: {
            const RosieSpeakerProfile *sp = settings_selected_speaker(s);
            if (!sp) return 0.0;
            for (int i = 0; i < 4; i++) {
                if (kProfRoleVals[i] == sp->role) return (double)i;
            }
            return 2.0;
        }
        case OID_PROF_LANG: {
            const RosieSpeakerProfile *sp = settings_selected_speaker(s);
            return (double)find_str_idx(kProfLangCodes, 6, sp ? sp->preferred_lang : "");
        }
        case OID_PROF_VOICE: {
            const RosieSpeakerProfile *sp = settings_selected_speaker(s);
            return (double)find_str_idx(kProfVoiceCodes, 6, sp ? sp->tts_voice : "");
        }
        case OID_PROF_REMOVE:      return 0.0;

        case OID_IOT_MQTT_ON:      return s->iot_cfg.mqtt_enabled ? 1.0 : 0.0;
        case OID_IOT_MQTT_HOST:    return 0.0;
        case OID_IOT_MQTT_PORT:    return (s->iot_cfg.mqtt_port == 8883) ? 1.0 : 0.0;
        case OID_IOT_MQTT_PASS:    return 0.0;
        case OID_IOT_HA_ON:        return s->iot_cfg.ha_enabled ? 1.0 : 0.0;
        case OID_IOT_HA_URL:       return 0.0;
        case OID_IOT_HA_TOKEN:     return 0.0;
        case OID_IOT_DISCOVER:     return 0.0;
        case OID_IOT_DEVICES:      return (double)s->iot_dev_sel;
    }
    return 0.0;
}

static RosieShortcutId opt_to_shortcut_id(OptId id) {
    switch (id) {
        case OID_SC_MEETING_HUB:   return ROSIE_SC_MEETING_HUB;
        case OID_SC_MEETING_SUBS:  return ROSIE_SC_MEETING_SUBTITLES;
        case OID_SC_MEETING_FILE:  return ROSIE_SC_MEETING_TRANSCRIBE;
        case OID_SC_MEETING_VAULT: return ROSIE_SC_MEETING_VAULT;
        case OID_SC_TRANSLATE:     return ROSIE_SC_TRANSLATE;
        case OID_SC_EDIT:          return ROSIE_SC_EDIT;
        case OID_SC_HISTORY:       return ROSIE_SC_HISTORY;
        case OID_SC_SETTINGS:      return ROSIE_SC_SETTINGS;
        case OID_SC_PASTE_LAST:
        default:                   return ROSIE_SC_PASTE_LAST;
    }
}

static void opt_format_value(const SettingsApp *s, const SettingOpt *opt, char *buf, size_t cap) {
    if (opt->kind == OPT_SHORTCUT) {
        RosieShortcutId sid = opt_to_shortcut_id(opt->id);
        const char *raw = s->cfg.shortcuts[sid];
        if (!raw || !*raw) {
            snprintf(buf, cap, "Unbound");
        } else {
            RosieShortcutSpec sp;
            if (rosie_shortcut_parse(raw, &sp)) {
                rosie_shortcut_format(&sp, buf, cap);
            } else {
                snprintf(buf, cap, "%s", raw);
            }
        }
        return;
    }
    if (opt->id == OID_AG_SKILLS) {
        uint32_t total = (s && s->skills_store) ? s->skills_store->count : 0u;
        uint32_t on_cnt = 0u;
        for (uint32_t i = 0; i < total; i++) {
            if (s->skills_store->items[i].enabled) on_cnt++;
        }
        if (total == 0u)        snprintf(buf, cap, "0 skills");
        else if (on_cnt == total) snprintf(buf, cap, "%u %s", total, total == 1u ? "skill" : "skills");
        else                    snprintf(buf, cap, "%u/%u on", on_cnt, total);
        return;
    }
    if (opt->id == OID_PRIV_VAULT_RECONCILE) {
        if (s->hub_status.db_ok) {
            snprintf(buf, cap, "v%u \xC2\xB7 %u files",
                     s->hub_status.db_schema_ver, s->hub_status.db_vault_files);
        } else {
            snprintf(buf, cap, "Sync");
        }
        return;
    }
    if (opt->id == OID_PRIV_AUDIT_VERIFY) {
        if (!s->hub_status.audit_present)  snprintf(buf, cap, "Clean");
        else if (s->hub_status.audit_ok)   snprintf(buf, cap, "OK (%zu)", s->hub_status.audit_entries);
        else                               snprintf(buf, cap, "Alert L%zu", s->hub_status.audit_bad_line);
        return;
    }
    if (opt->id == OID_PROF_MANAGE) {
        const RosieSpeakerProfile *sp = settings_selected_speaker(s);
        if (!sp) snprintf(buf, cap, "0 profiles");
        else     snprintf(buf, cap, "%.14s · %s", sp->name, rosie_role_name(sp->role));
        return;
    }
    if (opt->id == OID_PROF_RENAME) {
        const RosieSpeakerProfile *sp = settings_selected_speaker(s);
        snprintf(buf, cap, "%s", sp ? sp->name : "—");
        return;
    }
    if (opt->id == OID_PROF_AGENT_PROMPT) {
        const RosieSpeakerProfile *sp = settings_selected_speaker(s);
        if (!sp || !sp->agent_prompt[0]) snprintf(buf, cap, "Default");
        else snprintf(buf, cap, "%.18s…", sp->agent_prompt);
        return;
    }
    if (opt->id == OID_IOT_MQTT_HOST) {
        rosie_strlcpy(buf, s->iot_cfg.mqtt_host[0] ? s->iot_cfg.mqtt_host : "Paste", cap);
        return;
    }
    if (opt->id == OID_IOT_MQTT_PASS) {
        snprintf(buf, cap, "%s", s->iot_cfg.mqtt_pass[0] ? "Set" : "Unset");
        return;
    }
    if (opt->id == OID_IOT_HA_URL) {
        rosie_strlcpy(buf, s->iot_cfg.ha_url[0] ? s->iot_cfg.ha_url : "Paste", cap);
        return;
    }
    if (opt->id == OID_IOT_HA_TOKEN) {
        snprintf(buf, cap, "%s", s->iot_cfg.ha_token[0] ? "Set" : "Unset");
        return;
    }
    if (opt->id == OID_IOT_DISCOVER) {
        snprintf(buf, cap, "%s", s->iot_disc_busy ? "Syncing…" : "Sync");
        return;
    }
    if (opt->id == OID_IOT_DEVICES) {
        snprintf(buf, cap, "%zu %s", s->iot_cfg.device_count,
                 s->iot_cfg.device_count == 1u ? "device" : "devices");
        return;
    }
    if (opt->id == OID_SRV_PQ_PIN) {
        if (s->cfg.server_pq_pin && s->cfg.server_pq_pin[0]) {
            snprintf(buf, cap, "Set (%.4s…)", s->cfg.server_pq_pin);
        } else {
            snprintf(buf, cap, "Unset");
        }
        return;
    }
    if (opt->id == OID_BRIDGE_TOKEN) {
        snprintf(buf, cap, "%s", s->hub_status.bridge_token_present ? "Copy" : "Missing");
        return;
    }
    if (opt->kind == OPT_ACTION) {
        switch (opt->id) {
            case OID_PRIV_VAULT_PRIV:
            case OID_PRIV_VAULT_SHARED:
            case OID_MTG_VAULT:        snprintf(buf, cap, "Open"); break;
            case OID_PRIV_PANIC_LOCK:  snprintf(buf, cap, "Lock"); break;
            case OID_PROF_ENROLL:      snprintf(buf, cap, "5s Mic"); break;
            case OID_PROF_REMOVE:      snprintf(buf, cap, "%s", s->spk_remove_armed ? "Confirm" : "Delete"); break;
            case OID_MTG_RUN_SUBS:     snprintf(buf, cap, "Start"); break;
            case OID_MTG_TRANSCRIBE:   snprintf(buf, cap, "Pick"); break;
            case OID_TTS_TEST:         snprintf(buf, cap, "Speak"); break;
            default:                   snprintf(buf, cap, "Run"); break;
        }
        return;
    }
    double v = opt_get_value(s, opt->id);
    if (opt->kind == OPT_BOOL) {
        snprintf(buf, cap, "%s", v > 0.5 ? "On" : "Off");
        return;
    }
    if (opt->kind == OPT_CHOICE) {
        snprintf(buf, cap, "%s", opt_choice_label(s, opt->id, (int)lrint(v)));
        return;
    }
    switch (opt->id) {
        case OID_NOISE_GATE:
        case OID_CEILING_DB:       snprintf(buf, cap, "%.0f dB", v); break;
        case OID_MIC_GAIN:         snprintf(buf, cap, "%.1f×", v); break;
        case OID_PREVIEW_INTERVAL:
        case OID_DOUBLE_TAP:       snprintf(buf, cap, "%.0f ms", v); break;
        case OID_GLOW_INTENSITY:
        case OID_SOUND_VOL:
        case OID_TTS_VOL:          snprintf(buf, cap, "%.0f%%", v * 100.0); break;
        case OID_TTS_SPEED:        snprintf(buf, cap, "%.2f×", v); break;
        case OID_AG_MAX_STEPS:     snprintf(buf, cap, "%.0f steps", v); break;
        case OID_EDGE_MARGIN:
        case OID_SIDE_MARGIN:      snprintf(buf, cap, "%.0f px", v); break;
        case OID_AUTO_HIDE:        snprintf(buf, cap, "%.1f s", v); break;
        case OID_WAKE_THRESHOLD:   snprintf(buf, cap, "%.2f", v); break;
        case OID_WAKE_COOLDOWN:
        case OID_SILENCE_MS:
        case OID_MAX_WAIT_MS:      snprintf(buf, cap, "%.1f s", v / 1000.0); break;
        case OID_HIST_RAM:         snprintf(buf, cap, "%.0f", v); break;
        case OID_SRV_PORT:         snprintf(buf, cap, "%.0f", v); break;
        case OID_PRIV_QUIET_START:
        case OID_PRIV_QUIET_END:   snprintf(buf, cap, "%02d:00", CLAMP((int)lrint(v), 0, 23)); break;
        default:                   snprintf(buf, cap, "%.1f", v); break;
    }
}

static void settings_apply_position(SettingsApp *s);

/* ---------- Interactive Pairing Studio Helpers (QR + Clipboard Copy/Paste + Async Probe) ---------- */

static void settings_refresh_pair_qr(SettingsApp *s) {
    if (!s) return;
    char *cert_dir = rosie_tls_default_cert_dir();
    char cp[512] = "", kp[512] = "";
    bool cert_ok = cert_dir && rosie_tls_ensure_server_cert(cert_dir, cp, sizeof(cp), kp, sizeof(kp), s->pair_fp);
    free(cert_dir);
    if (!cert_ok) {
        s->pair_qr_valid = false;
        return;
    }

    if (!s->cfg.server_token || !*s->cfg.server_token) {
        char gen[65] = "";
        if (rosie_tls_generate_token(gen)) {
            char qbuf[80];
            snprintf(qbuf, sizeof(qbuf), "\"%s\"", gen);
            rosie_config_write_key(s->config_path, "server", "token", qbuf);
            free(s->cfg.server_token);
            s->cfg.server_token = rosie_strdup(gen);
        }
    }

    rosie_net_best_pair_host(s->cfg.server_public_host, !s->pair_use_lan, s->pair_ip, sizeof(s->pair_ip));
    int port = s->cfg.server_port > 0 ? s->cfg.server_port : 7878;
    if (rosie_remote_build_pair_uri(s->pair_ip, port,
                                    s->cfg.server_token ? s->cfg.server_token : "",
                                    s->pair_fp, s->pair_uri, sizeof(s->pair_uri))) {
        s->pair_qr_valid = rosie_qr_encode_str(s->pair_uri, &s->pair_qr);
    } else {
        s->pair_qr_valid = false;
    }
}

static bool settings_copy_clipboard_ex(const char *text, bool sensitive) {
    if (!text || !*text) return false;
    /* Feed wl-copy (with `--sensitive` for secrets/tokens) so clipboard persists cleanly! */
    g_autofree char *wlcopy = g_find_program_in_path("wl-copy");
    if (wlcopy) {
        char *argv_sens[] = { wlcopy, "--sensitive", NULL };
        char *argv_norm[] = { wlcopy, NULL };
        char **argv = sensitive ? argv_sens : argv_norm;
        gint stdin_fd = -1;
        if (g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
                                     NULL, &stdin_fd, NULL, NULL, NULL) && stdin_fd >= 0) {
            size_t len = strlen(text);
            size_t off = 0u;
            while (off < len) {
                ssize_t nw = write(stdin_fd, text + off, len - off);
                if (nw < 0) {
                    if (errno == EINTR) continue;
                    break;
                }
                if (nw == 0) break;
                off += (size_t)nw;
            }
            close(stdin_fd);
            if (off == len) {
                if (!sensitive) {
                    GdkDisplay *disp = gdk_display_get_default();
                    if (disp) {
                        GdkClipboard *cb = gdk_display_get_clipboard(disp);
                        if (cb) gdk_clipboard_set_text(cb, text);
                    }
                }
                return true;
            }
        }
    }
    GdkDisplay *disp = gdk_display_get_default();
    if (disp) {
        GdkClipboard *cb = gdk_display_get_clipboard(disp);
        if (cb) gdk_clipboard_set_text(cb, text);
        return true;
    }
    return false;
}

static bool settings_copy_clipboard(const char *text) {
    return settings_copy_clipboard_ex(text, false);
}

typedef struct {
    SettingsApp      *s;
    RosieRemoteParams params;
} ProbeJob;

static gpointer settings_probe_thread(gpointer arg) {
    ProbeJob *pj = (ProbeJob *)arg;
    RosieRemoteProbeResult res;
    rosie_remote_probe(&pj->params, 2500, &res);

    g_mutex_lock(&pj->s->probe_mu);
    if (res.ok) {
        snprintf(pj->s->probe_status, sizeof(pj->s->probe_status),
                 "Connected  ·  %s  ·  %.1f ms  ·  %s",
                 res.tls_version[0] ? res.tls_version : "TLSv1.3",
                 res.rtt_ms,
                 res.server_model[0] ? res.server_model : "Rosie");
    } else {
        snprintf(pj->s->probe_status, sizeof(pj->s->probe_status),
                 "Offline  ·  %s", res.error[0] ? res.error : "Cannot reach server");
    }
    pj->s->probe_inflight = false;
    pj->s->probe_dirty    = true;
    g_mutex_unlock(&pj->s->probe_mu);
    free(pj);
    return NULL;
}

typedef struct {
    SettingsApp *s;
    bool         remove;
} ModelsJob;

static gpointer settings_models_thread(gpointer arg) {
    ModelsJob *mj = (ModelsJob *)arg;
    SettingsApp *s = mj->s;
    char msg[128] = "";
    if (mj->remove && !atomic_load(&s->shutting_down)) {
        uint64_t freed = 0;
        int n = rosie_hw_models_remove_local(&freed);
        snprintf(msg, sizeof(msg),
                 n > 0 ? "Removed %d file(s)  ·  Freed %.2f GB" : "No local cached GGUFs found",
                 n, (double)freed / (1024.0 * 1024.0 * 1024.0));
    }
    int cnt = 0;
    uint64_t bytes = atomic_load(&s->shutting_down) ? 0u : rosie_hw_models_disk_bytes(&cnt);

    g_mutex_lock(&s->probe_mu);
    s->models_cnt     = cnt;
    s->models_bytes   = bytes;
    s->models_valid   = true;
    s->models_scan_us = g_get_monotonic_time();
    if (mj->remove) rosie_strlcpy(s->models_msg, msg, sizeof(s->models_msg));
    s->models_busy    = false;
    s->probe_dirty    = true;
    g_mutex_unlock(&s->probe_mu);
    free(mj);
    return NULL;
}

/* Run blocking GGUF disk walk / deletion off the 144 Hz GTK main thread on a joined worker. */
static void settings_start_models_job(SettingsApp *s, bool remove) {
    if (!s || s->closing || atomic_load(&s->shutting_down)) return;
    g_mutex_lock(&s->probe_mu);
    if (s->models_busy) {
        g_mutex_unlock(&s->probe_mu);
        return;
    }
    s->models_busy = true;
    if (remove) {
        rosie_strlcpy(s->models_msg, "Removing cached GGUFs…", sizeof(s->models_msg));
        s->probe_dirty = true;
    }
    g_mutex_unlock(&s->probe_mu);

    if (s->models_thread) {
        GThread *old = s->models_thread;
        s->models_thread = NULL;
        g_thread_join(old);
    }

    ModelsJob *mj = (ModelsJob *)calloc(1u, sizeof(*mj));
    if (!mj) {
        g_mutex_lock(&s->probe_mu);
        s->models_busy = false;
        g_mutex_unlock(&s->probe_mu);
        return;
    }
    mj->s = s;
    mj->remove = remove;
    s->models_thread = g_thread_new("rosie-models-io", settings_models_thread, mj);
    if (!s->models_thread) {
        free(mj);
        g_mutex_lock(&s->probe_mu);
        s->models_busy = false;
        g_mutex_unlock(&s->probe_mu);
    }
}

static void settings_start_remote_probe(SettingsApp *s) {
    if (!s || atomic_load(&s->shutting_down)) return;
    if (!s->cfg.remote_host || !*s->cfg.remote_host) {
        g_mutex_lock(&s->probe_mu);
        snprintf(s->probe_status, sizeof(s->probe_status), "Not paired yet  ·  Select Paste & Pair (or Ctrl+V)");
        s->probe_dirty = true;
        g_mutex_unlock(&s->probe_mu);
        return;
    }
    g_mutex_lock(&s->probe_mu);
    if (s->probe_inflight) {
        g_mutex_unlock(&s->probe_mu);
        return;
    }
    s->probe_inflight = true;
    snprintf(s->probe_status, sizeof(s->probe_status), "Testing TLS 1.3 -> %s:%d ...",
             s->cfg.remote_host, s->cfg.remote_port > 0 ? s->cfg.remote_port : 7878);
    s->probe_dirty = true;
    g_mutex_unlock(&s->probe_mu);

    /* Prior probe finished (probe_inflight was false) — join its handle before spawning next. */
    if (s->probe_thread) {
        GThread *old = s->probe_thread;
        s->probe_thread = NULL;
        g_thread_join(old);
    }

    ProbeJob *pj = (ProbeJob *)calloc(1, sizeof(*pj));
    if (!pj) {
        g_mutex_lock(&s->probe_mu);
        s->probe_inflight = false;
        g_mutex_unlock(&s->probe_mu);
        return;
    }
    pj->s = s;
    rosie_strlcpy(pj->params.host, s->cfg.remote_host, sizeof(pj->params.host));
    pj->params.port = s->cfg.remote_port > 0 ? s->cfg.remote_port : 7878;
    rosie_strlcpy(pj->params.token, s->cfg.remote_token ? s->cfg.remote_token : "", sizeof(pj->params.token));
    rosie_strlcpy(pj->params.cert_pin, s->cfg.remote_cert_pin ? s->cfg.remote_cert_pin : "", sizeof(pj->params.cert_pin));
    rosie_strlcpy(pj->params.device_name, "rosie-settings", sizeof(pj->params.device_name));
    pj->params.codec_pref = s->cfg.remote_codec;

    s->probe_thread = g_thread_new("rosie-probe", settings_probe_thread, pj);
    if (!s->probe_thread) {
        free(pj);
        g_mutex_lock(&s->probe_mu);
        s->probe_inflight = false;
        g_mutex_unlock(&s->probe_mu);
    }
}

static void settings_apply_pair_clip(SettingsApp *s, const char *clip) {
    if (!s || atomic_load(&s->shutting_down)) return;
    if (!clip || !*clip) {
        g_mutex_lock(&s->probe_mu);
        snprintf(s->probe_status, sizeof(s->probe_status), "Clipboard is empty — copy pairing link on host first");
        s->probe_dirty = true;
        g_mutex_unlock(&s->probe_mu);
        return;
    }
    char host[128] = "", tok[128] = "", pin[65] = "";
    int port = 7878;
    if (!rosie_remote_parse_pair_uri(clip, host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin))) {
        g_mutex_lock(&s->probe_mu);
        snprintf(s->probe_status, sizeof(s->probe_status), "Clipboard has no valid rosie:// pairing link");
        s->probe_dirty = true;
        g_mutex_unlock(&s->probe_mu);
        return;
    }

    char qbuf[256];
    s->cfg.remote_enabled = true;
    free(s->cfg.remote_host);     s->cfg.remote_host     = rosie_strdup(host);
    s->cfg.remote_port = port;
    free(s->cfg.remote_token);    s->cfg.remote_token    = rosie_strdup(tok);
    free(s->cfg.remote_cert_pin); s->cfg.remote_cert_pin = rosie_strdup(pin);

    rosie_config_write_key(s->config_path, "remote", "enabled", "true");
    snprintf(qbuf, sizeof(qbuf), "\"%s\"", host);
    rosie_config_write_key(s->config_path, "remote", "host", qbuf);
    snprintf(qbuf, sizeof(qbuf), "%d", port);
    rosie_config_write_key(s->config_path, "remote", "port", qbuf);
    snprintf(qbuf, sizeof(qbuf), "\"%s\"", tok);
    rosie_config_write_key(s->config_path, "remote", "token", qbuf);
    snprintf(qbuf, sizeof(qbuf), "\"%s\"", pin);
    rosie_config_write_key(s->config_path, "remote", "cert_pin", qbuf);

    s->needs_redraw = true;
    settings_start_remote_probe(s);
}

static void settings_apply_iot_clip(SettingsApp *s, ClipPasteMode mode, const char *clip) {
    if (!s || atomic_load(&s->shutting_down)) return;
    if (!clip || !*clip) {
        settings_show_toast(s, "Clipboard is empty", 1.8);
        return;
    }
    char *copy = rosie_strdup(clip);
    if (!copy) return;
    char *val = rosie_str_trim_inplace(copy);
    if (!val || !*val) {
        free(copy);
        settings_show_toast(s, "Clipboard is empty", 1.8);
        return;
    }
    if (mode == CLIP_PASTE_IOT_MQTT_HOST) {
        rosie_strlcpy(s->iot_cfg.mqtt_host, val, sizeof(s->iot_cfg.mqtt_host));
        s->iot_cfg.mqtt_enabled = true;
        rosie_iot_config_sync_flags(&s->iot_cfg);
        (void)rosie_iot_config_save(s->iot_path, &s->iot_cfg);
        settings_refresh_hub_status(s, false);
        settings_show_toast(s, "Saved MQTT broker host (0600)", 1.8);
    } else if (mode == CLIP_PASTE_IOT_MQTT_PASS) {
        rosie_strlcpy(s->iot_cfg.mqtt_pass, val, sizeof(s->iot_cfg.mqtt_pass));
        (void)rosie_iot_config_save(s->iot_path, &s->iot_cfg);
        settings_show_toast(s, "Saved MQTT password (0600)", 1.8);
    } else if (mode == CLIP_PASTE_IOT_HA_URL) {
        if (!rosie_str_starts_with(val, "http://") && !rosie_str_starts_with(val, "https://")) {
            snprintf(s->iot_cfg.ha_url, sizeof(s->iot_cfg.ha_url), "http://%s", val);
        } else {
            rosie_strlcpy(s->iot_cfg.ha_url, val, sizeof(s->iot_cfg.ha_url));
        }
        s->iot_cfg.ha_enabled = true;
        rosie_iot_config_sync_flags(&s->iot_cfg);
        (void)rosie_iot_config_save(s->iot_path, &s->iot_cfg);
        settings_refresh_hub_status(s, false);
        settings_show_toast(s, "Saved Home Assistant URL (0600)", 1.8);
    } else if (mode == CLIP_PASTE_IOT_HA_TOKEN) {
        rosie_strlcpy(s->iot_cfg.ha_token, val, sizeof(s->iot_cfg.ha_token));
        (void)rosie_iot_config_save(s->iot_path, &s->iot_cfg);
        settings_show_toast(s, "Saved Home Assistant token (0600)", 1.8);
    } else if (mode == CLIP_PASTE_PROF_RENAME && s->rename_active) {
        rosie_strlcpy(s->rename_buf, val, sizeof(s->rename_buf));
        s->rename_pristine = false;
        s->needs_redraw = true;
    } else if (mode == CLIP_PASTE_PROF_AGENT_PROMPT) {
        settings_reload_speakers(s);
        const RosieSpeakerProfile *sp = settings_selected_speaker(s);
        if (sp && rosie_spk_vault_set_agent_prompt(&s->spk_vault, sp->name, val)) {
            char *spath = rosie_spk_vault_default_path();
            if (spath) {
                (void)rosie_spk_vault_save(&s->spk_vault, spath);
                free(spath);
            }
            settings_show_toast(s, "Saved profile agent instructions", 1.8);
            s->needs_redraw = true;
        }
    }
    rosie_secure_zero(copy, strlen(copy));
    free(copy);
}

static void on_pair_clip_ready(GObject *src, GAsyncResult *res, gpointer ud) {
    g_autoptr(GError) err = NULL;
    g_autofree char *clip = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(src), res, &err);
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) return;
    SettingsApp *s = (SettingsApp *)ud;
    if (!s || atomic_load(&s->shutting_down)) return;
    if (s->clip_paste_mode == CLIP_PASTE_PAIR_REMOTE) {
        settings_apply_pair_clip(s, clip);
    } else {
        settings_apply_iot_clip(s, s->clip_paste_mode, clip);
    }
}

static void settings_paste_clip_for(SettingsApp *s, ClipPasteMode mode) {
    if (!s || atomic_load(&s->shutting_down)) return;
    s->clip_paste_mode = mode;
    GdkDisplay *disp = gdk_display_get_default();
    GdkClipboard *cb = disp ? gdk_display_get_clipboard(disp) : NULL;
    if (!cb) {
        if (mode == CLIP_PASTE_PAIR_REMOTE) settings_apply_pair_clip(s, NULL);
        else                                settings_apply_iot_clip(s, mode, NULL);
        return;
    }
    /* Non-blocking GTK4 async clipboard read (cancelled cleanly on teardown via s->cancellable). */
    gdk_clipboard_read_text_async(cb, s->cancellable, on_pair_clip_ready, s);
}

static void settings_paste_and_pair(SettingsApp *s) {
    settings_paste_clip_for(s, CLIP_PASTE_PAIR_REMOTE);
}

static void settings_exec_pair_host(SettingsApp *s) {
    if (!s) return;
    if (!s->pair_qr_valid) settings_refresh_pair_qr(s);
    if (s->pair_host_idx == 0) {
        if (!s->cfg.server_enabled) {
            s->cfg.server_enabled = true;
            rosie_config_write_key(s->config_path, "server", "enabled", "true");
        }
        if (!s->pair_uri[0]) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "TLS certificate unavailable");
        } else if (settings_copy_clipboard(s->pair_uri)) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Copied pairing link!");
        } else {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Clipboard unavailable");
        }
    } else if (s->pair_host_idx == 1) {
        const char *sec = (s->cfg.server_token && s->cfg.server_token[0]) ? s->cfg.server_token : "";
        if (!sec[0]) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Secret Key not ready");
        } else if (settings_copy_clipboard(sec)) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Copied Secret Key!");
        } else {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Clipboard unavailable");
        }
    } else if (s->pair_host_idx == 2) {
        if (!s->pair_fp[0]) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Host Key unavailable");
        } else if (settings_copy_clipboard(s->pair_fp)) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Copied Host Key!");
        } else {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Clipboard unavailable");
        }
    } else if (s->pair_host_idx == 3) {
        s->pair_use_lan = !s->pair_use_lan;
        settings_refresh_pair_qr(s);
        snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Host IP: %s", s->pair_ip);
    } else if (s->pair_host_idx == 4) {
        char new_tok[65] = "";
        if (rosie_tls_generate_token(new_tok)) {
            char qtok[80];
            snprintf(qtok, sizeof(qtok), "\"%s\"", new_tok);
            rosie_config_write_key(s->config_path, "server", "token", qtok);
            free(s->cfg.server_token);
            s->cfg.server_token = rosie_strdup(new_tok);
            settings_refresh_pair_qr(s);
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Secret Key rotated");
        }
    } else {
        s->cfg.server_enabled = !s->cfg.server_enabled;
        rosie_config_write_key(s->config_path, "server", "enabled", s->cfg.server_enabled ? "true" : "false");
        snprintf(s->net_action_msg, sizeof(s->net_action_msg),
                 s->cfg.server_enabled ? "Host enabled" : "Host paused");
    }
}

static void settings_exec_pair_remote(SettingsApp *s) {
    if (!s) return;
    if (s->pair_remote_idx == 0) {
        settings_paste_and_pair(s);
    } else if (s->pair_remote_idx == 1) {
        settings_start_remote_probe(s);
    } else {
        s->cfg.remote_enabled = false;
        rosie_config_write_key(s->config_path, "remote", "enabled", "false");
        g_mutex_lock(&s->probe_mu);
        snprintf(s->probe_status, sizeof(s->probe_status), "Disconnected  ·  Switched back to local model");
        g_mutex_unlock(&s->probe_mu);
    }
}

static void settings_save_and_apply(SettingsApp *s, const SettingOpt *opt, double raw_val) {
    char tval[64];
    const char *p = s->config_path;

    switch (opt->id) {
        case OID_NOISE_GATE:
            s->cfg.audio_noise_gate_db = CLAMP(raw_val, -60.0, -10.0);
            fmt_toml_double(tval, sizeof(tval), "%.1f", s->cfg.audio_noise_gate_db);
            rosie_config_write_key(p, "audio", "noise_gate_db", tval);
            break;
        case OID_PAUSE_MEDIA:
            s->cfg.audio_auto_pause_media = (raw_val > 0.5);
            rosie_config_write_key(p, "audio", "auto_pause_media", s->cfg.audio_auto_pause_media ? "true" : "false");
            break;
        case OID_MIC_GAIN:
            s->cfg.audio_gain = CLAMP(raw_val, 0.5, 3.0);
            settings_sync_rt_atomics(s);
            fmt_toml_double(tval, sizeof(tval), "%.2f", s->cfg.audio_gain);
            rosie_config_write_key(p, "audio", "gain", tval);
            break;
        case OID_CEILING_DB:
            s->cfg.audio_ceiling_db = CLAMP(raw_val, -18.0, -1.0);
            fmt_toml_double(tval, sizeof(tval), "%.1f", s->cfg.audio_ceiling_db);
            rosie_config_write_key(p, "audio", "ceiling_db", tval);
            break;
        case OID_PREVIEW_ENABLED:
            s->cfg.preview_enabled = (raw_val > 0.5);
            rosie_config_write_key(p, "preview", "enabled", s->cfg.preview_enabled ? "true" : "false");
            break;
        case OID_PREVIEW_INTERVAL:
            s->cfg.preview_interval_ms = CLAMP((int)lrint(raw_val), 250, 1000);
            snprintf(tval, sizeof(tval), "%d", s->cfg.preview_interval_ms);
            rosie_config_write_key(p, "preview", "interval_ms", tval);
            break;
        case OID_SOUND_FX:
            s->cfg.audio_sound_effects = (raw_val > 0.5);
            rosie_config_write_key(p, "audio", "sound_effects", s->cfg.audio_sound_effects ? "true" : "false");
            if (s->cfg.audio_sound_effects) settings_play_sfx_throttled(s, ROSIE_SFX_WAKE, s->cfg.audio_sound_volume);
            break;
        case OID_SOUND_VOL:
            s->cfg.audio_sound_volume = CLAMP(raw_val, 0.10, 1.0);
            fmt_toml_double(tval, sizeof(tval), "%.2f", s->cfg.audio_sound_volume);
            rosie_config_write_key(p, "audio", "sound_volume", tval);
            settings_play_sfx_throttled(s, ROSIE_SFX_START, s->cfg.audio_sound_volume);
            break;

        case OID_POSITION: {
            if (s->hub_nav.screen != ROSIE_HUB_SCREEN_SETTINGS || s->blur_list.active) return;
            int idx = CLAMP((int)lrint(raw_val), 0, 6);
            s->cfg.position = (VoxPosition)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kPosNames[idx]);
            rosie_config_write_key(p, "hud", "position", tval);
            settings_apply_position(s);
            break;
        }
        case OID_THEME: {
            int idx = CLAMP((int)lrint(raw_val), 0, 6);
            const char *tname = kThemeNames[idx];
            const char *lang  = (s->active_lang && *s->active_lang) ? s->active_lang : s->cfg.primary_language;
            if (rosie_str_ieq(tname, "crimson")) {
                if (!rosie_map_get(&s->cfg.named_themes, "crimson")) {
                    RosieNamedTheme *nt = (RosieNamedTheme *)calloc(1, sizeof(RosieNamedTheme));
                    if (nt) {
                        nt->count = 3;
                        nt->colors[0] = rosie_strdup("#e81e34");
                        nt->colors[1] = rosie_strdup("#ff4d5a");
                        nt->colors[2] = rosie_strdup("#ff8590");
                        rosie_map_set(&s->cfg.named_themes, "crimson", nt);
                    }
                    rosie_config_write_key(p, "themes", "crimson", "[\"#e81e34\", \"#ff4d5a\", \"#ff8590\"]");
                }
                if (lang && *lang) {
                    char *lk = rosie_utf8_tolower(lang);
                    rosie_config_write_key(p, "language.themes", lk, "\"crimson\"");
                    rosie_map_set(&s->cfg.lang_themes, lk, rosie_strdup("crimson"));
                    free(lk);
                }
            } else {
                if (rosie_str_ieq(tname, "custom") && s->cfg.custom_color_count < 3) {
                    custom_theme_seed_from_active(s);
                    custom_theme_sync_cfg(s);
                    char arr[96];
                    snprintf(arr, sizeof(arr), "[\"%s\", \"%s\", \"%s\"]",
                             s->cfg.custom_colors[0], s->cfg.custom_colors[1], s->cfg.custom_colors[2]);
                    rosie_config_write_key(p, "hud", "custom_colors", arr);
                }
                vox_palette_parse(tname, &s->cfg.palette);
                snprintf(tval, sizeof(tval), "\"%s\"", tname);
                rosie_config_write_key(p, "hud", "palette", tval);
                if (lang && *lang) {
                    char *lk = rosie_utf8_tolower(lang);
                    rosie_config_write_key(p, "language.themes", lk, tval);
                    rosie_map_set(&s->cfg.lang_themes, lk, rosie_strdup(tname));
                    free(lk);
                }
            }
            break;
        }
        case OID_GLOW_INTENSITY:
            s->cfg.glow_intensity = CLAMP(raw_val, 0.0, 1.8);
            fmt_toml_double(tval, sizeof(tval), "%.2f", s->cfg.glow_intensity);
            rosie_config_write_key(p, "hud", "glow_intensity", tval);
            break;
        case OID_CAPTIONS: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            s->cfg.preview_expressive = (VoxExpressiveMode)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kCapNames[idx]);
            rosie_config_write_key(p, "preview", "expressive_text", tval);
            break;
        }
        case OID_EDGE_MARGIN:
            s->cfg.edge_margin_px = CLAMP((int)lrint(raw_val), 8, 64);
            snprintf(tval, sizeof(tval), "%d", s->cfg.edge_margin_px);
            rosie_config_write_key(p, "hud", "edge_margin_px", tval);
            s->last_edge_margin = -1;
            break;
        case OID_SIDE_MARGIN:
            s->cfg.side_margin_px = CLAMP((int)lrint(raw_val), 8, 96);
            snprintf(tval, sizeof(tval), "%d", s->cfg.side_margin_px);
            rosie_config_write_key(p, "hud", "side_margin_px", tval);
            settings_apply_position(s);
            break;
        case OID_AUTO_HIDE:
            s->cfg.auto_hide_secs = CLAMP(raw_val, 1.5, 10.0);
            fmt_toml_double(tval, sizeof(tval), "%.1f", s->cfg.auto_hide_secs);
            rosie_config_write_key(p, "hud", "auto_hide_secs", tval);
            break;
        case OID_DEBUG_MASCOT: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            s->cfg.debug_mascot_hud = (VoxMascotHudMode)idx;
            settings_sync_rt_atomics(s);
            snprintf(tval, sizeof(tval), "\"%s\"", kMascotNames[idx]);
            rosie_config_write_key(p, "debug", "mascot_hud", tval);
            break;
        }
        case OID_DEBUG_MASCOT_COLOR: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            s->cfg.debug_mascot_color = (VoxMascotColorMode)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kMascotColorNames[idx]);
            rosie_config_write_key(p, "debug", "mascot_color", tval);
            break;
        }
        case OID_DEBUG_CU_RADAR:
            s->cfg.debug_cu_radar = (raw_val >= 0.5);
            rosie_config_write_key(p, "debug", "cu_radar", s->cfg.debug_cu_radar ? "true" : "false");
            break;

        case OID_LLM_PROVIDER: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            free(s->cfg.llm_provider);
            s->cfg.llm_provider = rosie_strdup(kLlmProvNames[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kLlmProvNames[idx]);
            rosie_config_write_key(p, "llm", "provider", tval);
            s->cfg.remote_enabled = (idx == 2);
            rosie_config_write_key(p, "remote", "enabled", s->cfg.remote_enabled ? "true" : "false");
            break;
        }
        case OID_HW_TIER: {
            int idx = CLAMP((int)lrint(raw_val), 0, 3);
            if (idx == 3) {
                s->cfg.remote_enabled = true;
                free(s->cfg.llm_provider);
                s->cfg.llm_provider = rosie_strdup("remote");
                rosie_config_write_key(p, "llm", "provider", "\"remote\"");
                rosie_config_write_key(p, "remote", "enabled", "true");
            } else {
                s->cfg.remote_enabled = false;
                free(s->cfg.llm_provider);
                s->cfg.llm_provider = rosie_strdup("local");
                rosie_config_write_key(p, "llm", "provider", "\"local\"");
                rosie_config_write_key(p, "remote", "enabled", "false");
                RosieTierSpec sp = rosie_hw_tier_spec((RosieHwTier)idx);
                free(s->cfg.llm_model);
                s->cfg.llm_model      = rosie_strdup(sp.model_tag);
                s->cfg.llm_use_gpu    = sp.use_gpu;
                s->cfg.llm_gpu_layers = sp.gpu_layers;
                s->cfg.llm_n_ctx      = sp.n_ctx;
                snprintf(tval, sizeof(tval), "\"%s\"", sp.model_tag);
                rosie_config_write_key(p, "llm", "model", tval);
                rosie_config_write_key(p, "llm", "use_gpu", sp.use_gpu ? "true" : "false");
                snprintf(tval, sizeof(tval), "%d", sp.gpu_layers);
                rosie_config_write_key(p, "llm", "gpu_layers", tval);
                snprintf(tval, sizeof(tval), "%d", sp.n_ctx);
                rosie_config_write_key(p, "llm", "n_ctx", tval);
            }
            break;
        }
        case OID_LLM_N_CTX: {
            int idx = CLAMP((int)lrint(raw_val), 0, 4);
            s->cfg.llm_n_ctx = kLlmCtxVals[idx];
            snprintf(tval, sizeof(tval), "%d", s->cfg.llm_n_ctx);
            rosie_config_write_key(p, "llm", "n_ctx", tval);
            break;
        }
        case OID_LLM_THREADS: {
            int idx = CLAMP((int)lrint(raw_val), 0, 4);
            s->cfg.llm_threads = kLlmThrVals[idx];
            snprintf(tval, sizeof(tval), "%d", s->cfg.llm_threads);
            rosie_config_write_key(p, "llm", "threads", tval);
            break;
        }
        case OID_REMOVE_MODELS: {
            int idx = CLAMP((int)lrint(raw_val), 0, 1);
            if (idx == 1) {
                /* Run blocking multi-GB GGUF removal off the GTK main thread on a joined worker. */
                settings_start_models_job(s, true);
            }
            break;
        }
        case OID_CLEANUP_MODE: {
            int idx = CLAMP((int)lrint(raw_val), 0, 3);
            s->cfg.cleanup_mode = kCleanupModes[idx];
            snprintf(tval, sizeof(tval), "\"%s\"", kCleanupNames[idx]);
            rosie_config_write_key(p, "llm", "cleanup_mode", tval);
            break;
        }
        case OID_SPECULATIVE:
            s->cfg.llm_speculative = (raw_val > 0.5);
            rosie_config_write_key(p, "llm", "speculative", s->cfg.llm_speculative ? "true" : "false");
            break;
        case OID_KV_CACHE: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            free(s->cfg.llm_kv_cache);
            s->cfg.llm_kv_cache = rosie_strdup(kKvNames[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kKvNames[idx]);
            rosie_config_write_key(p, "llm", "kv_cache", tval);
            break;
        }
        case OID_APP_AWARE:
            s->cfg.app_aware = (raw_val > 0.5);
            rosie_config_write_key(p, "llm", "app_aware", s->cfg.app_aware ? "true" : "false");
            break;
        case OID_SCREEN_CTX:
            s->cfg.llm_screen_context = (raw_val > 0.5);
            rosie_config_write_key(p, "llm", "screen_context", s->cfg.llm_screen_context ? "true" : "false");
            break;
        case OID_IDLE_UNLOAD: {
            int idx = CLAMP((int)lrint(raw_val), 0, 4);
            int secs = kIdleVals[idx];
            s->cfg.asr_idle_unload_secs = secs;
            s->cfg.llm_idle_unload_secs = secs;
            snprintf(tval, sizeof(tval), "%d", secs);
            rosie_config_write_key(p, "asr", "idle_unload_secs", tval);
            rosie_config_write_key(p, "llm", "idle_unload_secs", tval);
            break;
        }
        case OID_ON_DEMAND:
            s->cfg.asr_on_demand_loading = (raw_val > 0.5);
            s->cfg.llm_on_demand_loading = s->cfg.asr_on_demand_loading;
            rosie_config_write_key(p, "asr", "on_demand_loading", s->cfg.asr_on_demand_loading ? "true" : "false");
            rosie_config_write_key(p, "llm", "on_demand_loading", s->cfg.llm_on_demand_loading ? "true" : "false");
            break;
        case OID_GAME_MODE:
            s->cfg.game_mode_enabled = (raw_val > 0.5);
            rosie_config_write_key(p, "game_mode", "enabled", s->cfg.game_mode_enabled ? "true" : "false");
            break;

        case OID_PRIMARY_LANG: {
            int idx = CLAMP((int)lrint(raw_val), 0, 9);
            free(s->cfg.primary_language);
            s->cfg.primary_language = rosie_strdup(kLangCodes[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kLangCodes[idx]);
            rosie_config_write_key(p, "language", "primary", tval);
            break;
        }
        case OID_SECONDARY_LANG: {
            int idx = CLAMP((int)lrint(raw_val), 0, 9);
            free(s->cfg.secondary_language);
            s->cfg.secondary_language = rosie_strdup(kLangCodes[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kLangCodes[idx]);
            rosie_config_write_key(p, "language", "secondary", tval);
            break;
        }
        case OID_TRANSLATE_TARGET: {
            int idx = CLAMP((int)lrint(raw_val), 0, 10);
            free(s->cfg.translate_target_lang);
            s->cfg.translate_target_lang = rosie_strdup(kTransCodes[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kTransCodes[idx]);
            rosie_config_write_key(p, "translate", "target", tval);
            break;
        }
        case OID_PRIMARY_THEME: {
            int idx = CLAMP((int)lrint(raw_val), 0, 6);
            const char *l = s->cfg.primary_language ? s->cfg.primary_language : "en";
            rosie_map_set(&s->cfg.lang_themes, l, rosie_strdup(kThemeNames[idx]));
            snprintf(tval, sizeof(tval), "\"%s\"", kThemeNames[idx]);
            rosie_config_write_key(p, "language.themes", l, tval);
            break;
        }
        case OID_SECONDARY_THEME: {
            int idx = CLAMP((int)lrint(raw_val), 0, 6);
            const char *l = s->cfg.secondary_language ? s->cfg.secondary_language : "tr";
            rosie_map_set(&s->cfg.lang_themes, l, rosie_strdup(kThemeNames[idx]));
            snprintf(tval, sizeof(tval), "\"%s\"", kThemeNames[idx]);
            rosie_config_write_key(p, "language.themes", l, tval);
            break;
        }

        case OID_WAKE_ENABLED:
            s->cfg.wake_enabled = (raw_val > 0.5);
            rosie_config_write_key(p, "wake", "enabled", s->cfg.wake_enabled ? "true" : "false");
            break;
        case OID_WAKE_THRESHOLD:
            s->cfg.wake_threshold = CLAMP(raw_val, 0.25, 0.85);
            fmt_toml_double(tval, sizeof(tval), "%.2f", s->cfg.wake_threshold);
            rosie_config_write_key(p, "wake", "threshold", tval);
            break;
        case OID_WAKE_VERIFY:
            s->cfg.wake_verify_audio = (raw_val > 0.5);
            rosie_config_write_key(p, "wake", "verify_audio", s->cfg.wake_verify_audio ? "true" : "false");
            break;
        case OID_WAKE_COOLDOWN:
            s->cfg.wake_cooldown_ms = CLAMP((int)lrint(raw_val), 500, 6000);
            snprintf(tval, sizeof(tval), "%d", s->cfg.wake_cooldown_ms);
            rosie_config_write_key(p, "wake", "cooldown_ms", tval);
            break;
        case OID_AUTO_STOP:
            s->cfg.auto_stop_enabled = (raw_val > 0.5);
            rosie_config_write_key(p, "wake", "auto_stop", s->cfg.auto_stop_enabled ? "true" : "false");
            break;
        case OID_SILENCE_MS:
            s->cfg.auto_stop_silence_ms = CLAMP((int)lrint(raw_val), 1200, 6000);
            snprintf(tval, sizeof(tval), "%d", s->cfg.auto_stop_silence_ms);
            rosie_config_write_key(p, "wake", "auto_stop_silence_ms", tval);
            break;
        case OID_MAX_WAIT_MS:
            s->cfg.auto_stop_max_wait_ms = CLAMP((int)lrint(raw_val), 3000, 20000);
            snprintf(tval, sizeof(tval), "%d", s->cfg.auto_stop_max_wait_ms);
            rosie_config_write_key(p, "wake", "auto_stop_max_wait_ms", tval);
            break;
        case OID_AUTO_STOP_TOGGLE:
            s->cfg.auto_stop_on_toggle = (raw_val > 0.5);
            rosie_config_write_key(p, "wake", "auto_stop_on_toggle", s->cfg.auto_stop_on_toggle ? "true" : "false");
            break;

        case OID_VOICE_CMDS:
            s->cfg.commands_enabled = (raw_val > 0.5);
            rosie_config_write_key(p, "commands", "enabled", s->cfg.commands_enabled ? "true" : "false");
            break;
        case OID_TRAILING_SEND:
            s->cfg.commands_trailing_send = (raw_val > 0.5);
            rosie_config_write_key(p, "commands", "trailing_send", s->cfg.commands_trailing_send ? "true" : "false");
            break;
        case OID_TRAILING_SPACE:
            s->cfg.asr_trailing_space = (raw_val > 0.5);
            rosie_config_write_key(p, "asr", "trailing_space", s->cfg.asr_trailing_space ? "true" : "false");
            break;
        case OID_RESTORE_CLIP:
            s->cfg.asr_restore_clipboard = (raw_val > 0.5);
            rosie_config_write_key(p, "asr", "restore_clipboard", s->cfg.asr_restore_clipboard ? "true" : "false");
            break;
        case OID_MAX_RECORD: {
            int idx = CLAMP((int)lrint(raw_val), 0, 4);
            s->cfg.asr_max_duration_secs = kMaxRecVals[idx];
            snprintf(tval, sizeof(tval), "%d", s->cfg.asr_max_duration_secs);
            rosie_config_write_key(p, "asr", "max_duration_secs", tval);
            break;
        }
        case OID_DOUBLE_TAP:
            s->cfg.double_tap_ms = CLAMP((int)lrint(raw_val), 200, 800);
            snprintf(tval, sizeof(tval), "%d", s->cfg.double_tap_ms);
            rosie_config_write_key(p, "hud", "double_tap_ms", tval);
            break;
        case OID_HIST_RAM: {
            int idx = CLAMP((int)lrint(raw_val), 0, 7);
            s->cfg.history_ram_limit = kRamVals[idx];
            snprintf(tval, sizeof(tval), "%d", s->cfg.history_ram_limit);
            rosie_config_write_key(p, "history", "ram_limit", tval);
            break;
        }
        case OID_HIST_DISK: {
            int idx = CLAMP((int)lrint(raw_val), 0, 7);
            if (idx == 0) {
                s->cfg.history_disk_enabled = false;
                rosie_config_write_key(p, "history", "disk_enabled", "false");
            } else {
                s->cfg.history_disk_enabled = true;
                s->cfg.history_disk_limit   = kDiskVals[idx];
                rosie_config_write_key(p, "history", "disk_enabled", "true");
                snprintf(tval, sizeof(tval), "%d", s->cfg.history_disk_limit);
                rosie_config_write_key(p, "history", "disk_limit", tval);
            }
            break;
        }

        case OID_MTG_CAPTURE: {
            int idx = CLAMP((int)lrint(raw_val), 0, 1);
            s->cfg.meeting_capture_mode = (RosieMeetingCaptureMode)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kMtgCapNames[idx]);
            rosie_config_write_key(p, "meeting", "capture", tval);
            break;
        }
        case OID_MTG_ARCHIVE:
            s->cfg.meeting_archive_audio = (raw_val > 0.5);
            rosie_config_write_key(p, "meeting", "archive_audio", s->cfg.meeting_archive_audio ? "true" : "false");
            break;
        case OID_MTG_TEMPLATE: {
            int idx = CLAMP((int)lrint(raw_val), 0, 5);
            free(s->cfg.meeting_template);
            s->cfg.meeting_template = rosie_strdup(kMtgTplNames[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kMtgTplNames[idx]);
            rosie_config_write_key(p, "meeting", "template", tval);
            break;
        }
        case OID_MTG_NUDGE:
            s->cfg.meeting_call_nudge = (raw_val > 0.5);
            rosie_config_write_key(p, "meeting", "call_nudge", s->cfg.meeting_call_nudge ? "true" : "false");
            break;
        case OID_MTG_SUBTITLES: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            s->cfg.meeting_subtitles = (RosieSubtitleMode)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kMtgSubNames[idx]);
            rosie_config_write_key(p, "meeting", "subtitles", tval);
            break;
        }
        case OID_MTG_DIARIZE:
            s->cfg.meeting_diarize = (raw_val > 0.5);
            rosie_config_write_key(p, "meeting", "diarize", s->cfg.meeting_diarize ? "true" : "false");
            break;
        case OID_MTG_INDICATOR:
            s->cfg.meeting_indicator = (raw_val > 0.5);
            rosie_config_write_key(p, "meeting", "live_indicator", s->cfg.meeting_indicator ? "true" : "false");
            break;
        case OID_MTG_RUN_SUBS: {
            int idx = CLAMP((int)lrint(raw_val), 0, 1);
            if (idx == 1) {
                char *argv[] = { "rosie", "meeting", "subtitles-start", NULL };
                g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
            }
            break;
        }
        case OID_MTG_TRANSCRIBE: {
            int idx = CLAMP((int)lrint(raw_val), 0, 1);
            if (idx == 1) {
                char *argv[] = { "rosie", "meeting", "transcribe-pick", NULL };
                g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
            }
            break;
        }
        case OID_MTG_VAULT: {
            int idx = CLAMP((int)lrint(raw_val), 0, 1);
            if (idx == 1) {
                char *argv[] = { "rosie", "meeting", "pick", NULL };
                g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
            }
            break;
        }
        case OID_AG_ENABLED:
            s->cfg.agent_enabled = (raw_val > 0.5);
            rosie_config_write_key(p, "agent", "enabled", s->cfg.agent_enabled ? "true" : "false");
            break;
        case OID_AG_SKILLS: {
            int max_i = s->skills_store ? (int)s->skills_store->count : 0;
            s->skill_sel_idx = CLAMP((int)lrint(raw_val), 0, max_i);
            return; /* browsing skills does not write config until Enter toggles or Backspace deletes */
        }
        case OID_AG_SAFETY: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            free(s->cfg.agent_safety_tier);
            s->cfg.agent_safety_tier = rosie_strdup(kAgSafetyNames[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kAgSafetyNames[idx]);
            rosie_config_write_key(p, "agent", "safety_tier", tval);
            break;
        }
        case OID_AG_MAX_STEPS: {
            int idx = CLAMP((int)lrint(raw_val), 0, 4);
            s->cfg.agent_max_steps = kAgStepVals[idx];
            snprintf(tval, sizeof(tval), "%d", s->cfg.agent_max_steps);
            rosie_config_write_key(p, "agent", "max_steps", tval);
            break;
        }
        case OID_AG_OCR:
            s->cfg.agent_ocr_enabled = (raw_val > 0.5);
            rosie_config_write_key(p, "agent", "ocr_enabled", s->cfg.agent_ocr_enabled ? "true" : "false");
            break;
        case OID_AG_VISION: {
            int max_i = (s->vlm_count > 0) ? (s->vlm_count - 1) : 1;
            int idx = CLAMP((int)lrint(raw_val), 0, max_i);
            const char *vname = (s->vlm_count > 0) ? s->vlm_names[idx] : (idx == 0 ? "auto" : "off");
            free(s->cfg.agent_vision_model);
            s->cfg.agent_vision_model = rosie_strdup(vname);
            s->cfg.agent_vision_specialist = !rosie_str_ieq(vname, "off");
            char qv[160];
            snprintf(qv, sizeof(qv), "\"%s\"", vname);
            rosie_config_write_key(p, "agent", "vision_model", qv);
            rosie_config_write_key(p, "agent", "vision_specialist",
                                   s->cfg.agent_vision_specialist ? "true" : "false");
            break;
        }
        case OID_AG_UIJIT:
            s->cfg.agent_uijit_enabled = (raw_val > 0.5);
            rosie_config_write_key(p, "agent", "uijit_enabled", s->cfg.agent_uijit_enabled ? "true" : "false");
            break;
        case OID_AG_WATCH:
            s->cfg.agent_watch_notify = (raw_val > 0.5);
            rosie_config_write_key(p, "agent", "watch_notify", s->cfg.agent_watch_notify ? "true" : "false");
            break;
        case OID_AG_RESET_JIT: {
            int idx = CLAMP((int)lrint(raw_val), 0, 1);
            if (idx == 1) {
                const char *home = g_get_home_dir();
                if (home && *home) {
                    g_autofree char *jp = g_build_filename(home, ".local", "share", "rosie", "uijit.bin", NULL);
                    unlink(jp);
                }
            }
            break;
        }
        case OID_TTS_ENABLED:
            s->cfg.tts_enabled = (raw_val > 0.5);
            rosie_config_write_key(p, "tts", "enabled", s->cfg.tts_enabled ? "true" : "false");
            if (!s->cfg.tts_enabled) settings_cancel_tts_preview(s);
            break;
        case OID_TTS_ENGINE: {
            int max_i = (s->tts_engine_count > 0) ? (s->tts_engine_count - 1) : 0;
            int idx = CLAMP((int)lrint(raw_val), 0, max_i);
            const char *en = (s->tts_engine_count > 0) ? s->tts_engine_names[idx] : "supertonic3";
            free(s->cfg.tts_engine);
            s->cfg.tts_engine = rosie_strdup(en);
            snprintf(tval, sizeof(tval), "\"%s\"", en);
            rosie_config_write_key(p, "tts", "engine", tval);
            settings_scan_voices(s);
            bool has_cur = false;
            for (int i = 0; i < s->tts_voice_count; i++) {
                if (s->cfg.tts_voice && rosie_str_ieq(s->tts_voice_names[i], s->cfg.tts_voice)) {
                    has_cur = true;
                    break;
                }
            }
            if (!has_cur && s->tts_voice_count > 0) {
                free(s->cfg.tts_voice);
                s->cfg.tts_voice = rosie_strdup(s->tts_voice_names[0]);
                snprintf(tval, sizeof(tval), "\"%s\"", s->cfg.tts_voice);
                rosie_config_write_key(p, "tts", "voice", tval);
            }
            settings_schedule_tts_preview(s, "Hi, I am Rosie.", s->cfg.tts_voice, 300);
            break;
        }
        case OID_TTS_VOICE: {
            int max_i = (s->tts_voice_count > 0) ? (s->tts_voice_count - 1) : 4;
            int idx = CLAMP((int)lrint(raw_val), 0, max_i);
            const char *vn = (s->tts_voice_count > 0) ? s->tts_voice_names[idx] : kTtsVoiceNames[CLAMP(idx, 0, 4)];
            free(s->cfg.tts_voice);
            s->cfg.tts_voice = rosie_strdup(vn);
            snprintf(tval, sizeof(tval), "\"%s\"", vn);
            rosie_config_write_key(p, "tts", "voice", tval);
            settings_schedule_tts_preview(s, "Hi, I am Rosie.", vn, 220);
            break;
        }
        case OID_TTS_SPEED:
            s->cfg.tts_speed = CLAMP(raw_val, 0.75, 1.50);
            g_ascii_formatd(tval, sizeof(tval), "%.2f", s->cfg.tts_speed);
            rosie_config_write_key(p, "tts", "speed", tval);
            break;
        case OID_TTS_VOL:
            s->cfg.tts_volume = CLAMP(raw_val, 0.10, 1.00);
            g_ascii_formatd(tval, sizeof(tval), "%.2f", s->cfg.tts_volume);
            rosie_config_write_key(p, "tts", "volume", tval);
            break;
        case OID_TTS_STEPS: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            s->cfg.tts_steps = kTtsStepVals[idx];
            snprintf(tval, sizeof(tval), "%d", s->cfg.tts_steps);
            rosie_config_write_key(p, "tts", "steps", tval);
            break;
        }
        case OID_TTS_ASK:
            s->cfg.tts_speak_ask = (raw_val > 0.5);
            rosie_config_write_key(p, "tts", "speak_ask", s->cfg.tts_speak_ask ? "true" : "false");
            break;
        case OID_TTS_NOTIFY:
            s->cfg.tts_speak_notify = (raw_val > 0.5);
            rosie_config_write_key(p, "tts", "speak_notify", s->cfg.tts_speak_notify ? "true" : "false");
            break;
        case OID_TTS_AUTO_LISTEN:
            s->cfg.tts_auto_listen = (raw_val > 0.5);
            rosie_config_write_key(p, "tts", "auto_listen", s->cfg.tts_auto_listen ? "true" : "false");
            break;
        case OID_TTS_TEST: {
            int idx = CLAMP((int)lrint(raw_val), 0, 1);
            if (idx == 1) {
                const char *v = (s->cfg.tts_voice && *s->cfg.tts_voice) ? s->cfg.tts_voice : "F1";
                settings_schedule_tts_preview(s, "Hello! Rosie is ready to help you hands-free.", v, 10);
            }
            break;
        }
        case OID_SC_MEETING_HUB:
        case OID_SC_MEETING_SUBS:
        case OID_SC_MEETING_FILE:
        case OID_SC_MEETING_VAULT:
        case OID_SC_TRANSLATE:
        case OID_SC_EDIT:
        case OID_SC_HISTORY:
        case OID_SC_SETTINGS:
        case OID_SC_PASTE_LAST:
            break;

        case OID_SRV_ENABLED:
            s->cfg.server_enabled = (raw_val > 0.5);
            rosie_config_write_key(p, "server", "enabled", s->cfg.server_enabled ? "true" : "false");
            if (s->cfg.server_enabled) settings_refresh_pair_qr(s);
            break;
        case OID_PAIR_HOST:
            s->pair_host_idx = CLAMP((int)lrint(raw_val), 0, 5);
            break;
        case OID_PAIR_REMOTE:
            s->pair_remote_idx = CLAMP((int)lrint(raw_val), 0, 2);
            break;
        case OID_SRV_PQ_PIN:
            s->pq_pin_idx = CLAMP((int)lrint(raw_val), 0, 2);
            return;
        case OID_BRIDGE_TOKEN:
            settings_copy_bridge_token(s);
            return;
        case OID_SRV_PORT:
            s->cfg.server_port = CLAMP((int)lrint(raw_val), 1024, 65535);
            snprintf(tval, sizeof(tval), "%d", s->cfg.server_port);
            rosie_config_write_key(p, "server", "port", tval);
            settings_refresh_pair_qr(s);
            break;
        case OID_REM_CODEC: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            s->cfg.remote_codec = (RosieNetCodec)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kCodecNames[idx]);
            rosie_config_write_key(p, "remote", "codec", tval);
            break;
        }
        case OID_SRV_WAKE:
            s->cfg.server_allow_wake_from_idle = (raw_val > 0.5);
            rosie_config_write_key(p, "server", "allow_wake_from_idle",
                                   s->cfg.server_allow_wake_from_idle ? "true" : "false");
            break;
        case OID_SRV_GAME_PAUSE:
            s->cfg.server_pause_in_game_mode = (raw_val > 0.5);
            rosie_config_write_key(p, "server", "pause_in_game_mode",
                                   s->cfg.server_pause_in_game_mode ? "true" : "false");
            break;
        case OID_REM_FALLBACK:
            s->cfg.remote_auto_fallback = (raw_val > 0.5);
            rosie_config_write_key(p, "remote", "auto_fallback",
                                   s->cfg.remote_auto_fallback ? "true" : "false");
            break;

        /* Privacy (M63-M64 / M73) */
        case OID_PRIV_INCOGNITO:
            s->cfg.privacy_incognito = (raw_val > 0.5);
            rosie_config_write_key(p, "privacy", "incognito", s->cfg.privacy_incognito ? "true" : "false");
            settings_send_agent_ipc(s, s->cfg.privacy_incognito ? "incognito-on" : "incognito-off");
            settings_refresh_hub_status(s, false);
            break;
        case OID_PRIV_AUTO_HUSH:
            s->cfg.privacy_auto_hush = (raw_val > 0.5);
            rosie_config_write_key(p, "privacy", "auto_hush", s->cfg.privacy_auto_hush ? "true" : "false");
            settings_refresh_hub_status(s, false);
            break;
        case OID_PRIV_VAULT_ENCRYPT:
            s->cfg.vault_encrypt_default = (raw_val > 0.5);
            rosie_config_write_key(p, "privacy", "vault_encrypt_default",
                                   s->cfg.vault_encrypt_default ? "true" : "false");
            settings_refresh_hub_status(s, false);
            break;
        case OID_PRIV_IDLE_LOCK: {
            int idx = CLAMP((int)lrint(raw_val), 0, 4);
            s->cfg.privacy_idle_lock_min = kIdleLockVals[idx];
            snprintf(tval, sizeof(tval), "%d", s->cfg.privacy_idle_lock_min);
            rosie_config_write_key(p, "privacy", "idle_lock_min", tval);
            settings_refresh_hub_status(s, false);
            break;
        }
        case OID_PRIV_QUIET_HOURS:
            s->cfg.privacy_quiet_hours = (raw_val > 0.5);
            rosie_config_write_key(p, "privacy", "quiet_hours", s->cfg.privacy_quiet_hours ? "true" : "false");
            settings_refresh_hub_status(s, false);
            break;
        case OID_PRIV_QUIET_START:
            s->cfg.privacy_quiet_start_hour = CLAMP((int)lrint(raw_val), 0, 23);
            snprintf(tval, sizeof(tval), "%d", s->cfg.privacy_quiet_start_hour);
            rosie_config_write_key(p, "privacy", "quiet_start_hour", tval);
            break;
        case OID_PRIV_QUIET_END:
            s->cfg.privacy_quiet_end_hour = CLAMP((int)lrint(raw_val), 0, 23);
            snprintf(tval, sizeof(tval), "%d", s->cfg.privacy_quiet_end_hour);
            rosie_config_write_key(p, "privacy", "quiet_end_hour", tval);
            break;
        case OID_PRIV_PANIC_LOCK:
            if ((int)lrint(raw_val) == 1) {
                settings_send_agent_ipc(s, "panic-lock");
                settings_show_toast(s, "Panic Lock engaged", 1.6);
                settings_close(s);
            }
            return;
        case OID_PRIV_VAULT_PRIV:
            if ((int)lrint(raw_val) == 1) settings_open_vault_dir(s, false);
            return;
        case OID_PRIV_VAULT_SHARED:
            if ((int)lrint(raw_val) == 1) settings_open_vault_dir(s, true);
            return;
        case OID_PRIV_VAULT_RECONCILE:
            if ((int)lrint(raw_val) == 1) settings_reconcile_vault_now(s);
            return;
        case OID_PRIV_AUDIT_VERIFY:
            if ((int)lrint(raw_val) == 1) settings_verify_audit_now(s);
            return;

        /* Profiles (M62 / M65 / M73) */
        case OID_PROF_MANAGE:
            if (s->spk_vault.count > 0u) {
                s->spk_sel_idx = CLAMP((int)lrint(raw_val), 0, (int)s->spk_vault.count - 1);
            }
            return;
        case OID_PROF_ENROLL:
            if ((int)lrint(raw_val) == 1) {
                s->editing = false;
                settings_enroll_start(s);
            }
            return;
        case OID_PROF_ROLE: {
            const RosieSpeakerProfile *sp = settings_selected_speaker(s);
            if (!sp) {
                settings_show_toast(s, "No profiles yet — Enroll Voice first", 1.8);
                return;
            }
            int idx = CLAMP((int)lrint(raw_val), 0, 3);
            RosieRole nr = kProfRoleVals[idx];
            if (sp->role == ROSIE_ROLE_OWNER && nr != ROSIE_ROLE_OWNER && settings_owner_count(s) <= 1u) {
                settings_show_toast(s, "Cannot demote sole Owner profile", 2.0);
                return;
            }
            char nm[64];
            rosie_strlcpy(nm, sp->name, sizeof(nm));
            if (rosie_spk_vault_set_role(&s->spk_vault, nm, nr) &&
                rosie_spk_vault_save(&s->spk_vault, s->spk_vault_path)) {
                settings_refresh_hub_status(s, false);
            }
            break;
        }
        case OID_PROF_LANG: {
            const RosieSpeakerProfile *sp = settings_selected_speaker(s);
            if (!sp) {
                settings_show_toast(s, "No profiles yet — Enroll Voice first", 1.8);
                return;
            }
            int idx = CLAMP((int)lrint(raw_val), 0, 5);
            char nm[64], voice[48];
            rosie_strlcpy(nm, sp->name, sizeof(nm));
            rosie_strlcpy(voice, sp->tts_voice, sizeof(voice));
            (void)rosie_spk_vault_set_prefs(&s->spk_vault, nm, kProfLangCodes[idx], voice);
            (void)rosie_spk_vault_save(&s->spk_vault, s->spk_vault_path);
            break;
        }
        case OID_PROF_VOICE: {
            const RosieSpeakerProfile *sp = settings_selected_speaker(s);
            if (!sp) {
                settings_show_toast(s, "No profiles yet — Enroll Voice first", 1.8);
                return;
            }
            int idx = CLAMP((int)lrint(raw_val), 0, 5);
            char nm[64], lang[16];
            rosie_strlcpy(nm, sp->name, sizeof(nm));
            rosie_strlcpy(lang, sp->preferred_lang, sizeof(lang));
            (void)rosie_spk_vault_set_prefs(&s->spk_vault, nm, lang, kProfVoiceCodes[idx]);
            (void)rosie_spk_vault_save(&s->spk_vault, s->spk_vault_path);
            if (kProfVoiceCodes[idx][0]) {
                settings_schedule_tts_preview(s, "Hi, I am Rosie.", kProfVoiceCodes[idx], 180);
            }
            break;
        }
        case OID_PROF_RENAME:
            if ((int)lrint(raw_val) == 1) settings_profile_rename_begin(s);
            return;
        case OID_PROF_AGENT_PROMPT:
            if ((int)lrint(raw_val) == 1) settings_paste_clip_for(s, CLIP_PASTE_PROF_AGENT_PROMPT);
            return;
        case OID_PROF_REMOVE:
            if ((int)lrint(raw_val) == 1) settings_profile_remove_selected(s);
            return;

        /* Smart Home (M69 / M73 / M76: Simultaneous MQTT + Home Assistant + Auto-Discovery) */
        case OID_IOT_MQTT_ON:
            s->iot_cfg.mqtt_enabled = (raw_val > 0.5);
            rosie_iot_config_sync_flags(&s->iot_cfg);
            (void)rosie_iot_config_save(s->iot_path, &s->iot_cfg);
            settings_refresh_hub_status(s, false);
            break;
        case OID_IOT_MQTT_HOST:
            if ((int)lrint(raw_val) == 1) settings_paste_clip_for(s, CLIP_PASTE_IOT_MQTT_HOST);
            return;
        case OID_IOT_MQTT_PORT: {
            int idx = CLAMP((int)lrint(raw_val), 0, 1);
            s->iot_cfg.mqtt_port = kIotPortVals[idx];
            (void)rosie_iot_config_save(s->iot_path, &s->iot_cfg);
            break;
        }
        case OID_IOT_MQTT_PASS: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            if (idx == 1) {
                settings_paste_clip_for(s, CLIP_PASTE_IOT_MQTT_PASS);
            } else if (idx == 2) {
                rosie_secure_zero(s->iot_cfg.mqtt_pass, sizeof(s->iot_cfg.mqtt_pass));
                (void)rosie_iot_config_save(s->iot_path, &s->iot_cfg);
                settings_show_toast(s, "Cleared MQTT password", 1.8);
            }
            return;
        }
        case OID_IOT_HA_ON:
            s->iot_cfg.ha_enabled = (raw_val > 0.5);
            rosie_iot_config_sync_flags(&s->iot_cfg);
            (void)rosie_iot_config_save(s->iot_path, &s->iot_cfg);
            settings_refresh_hub_status(s, false);
            break;
        case OID_IOT_HA_URL:
            if ((int)lrint(raw_val) == 1) settings_paste_clip_for(s, CLIP_PASTE_IOT_HA_URL);
            return;
        case OID_IOT_HA_TOKEN: {
            int idx = CLAMP((int)lrint(raw_val), 0, 2);
            if (idx == 1) {
                settings_paste_clip_for(s, CLIP_PASTE_IOT_HA_TOKEN);
            } else if (idx == 2) {
                rosie_secure_zero(s->iot_cfg.ha_token, sizeof(s->iot_cfg.ha_token));
                (void)rosie_iot_config_save(s->iot_path, &s->iot_cfg);
                settings_show_toast(s, "Cleared Home Assistant token", 1.8);
            }
            return;
        }
        case OID_MODEL_STUDIO:
            return;
        case OID_IOT_DISCOVER:
            if ((int)lrint(raw_val) == 1) settings_iot_discover_start(s);
            return;
        case OID_IOT_DEVICES:
            if (s->iot_cfg.device_count > 0u) {
                s->iot_dev_sel = CLAMP((int)lrint(raw_val), 0, (int)s->iot_cfg.device_count - 1);
            }
            return;
    }

    char vdisp[48];
    opt_format_value(s, opt, vdisp, sizeof(vdisp));
    snprintf(s->toast, sizeof(s->toast), "Saved · %s = %s", opt->label, vdisp);
    s->toast_until = s->anim_time + 1.5;
}

static void settings_open_model_studio(SettingsApp *s);

static void settings_step_value(SettingsApp *s, int dir);

static void on_model_studio_closed(void *ud) {
    SettingsApp *s = (SettingsApp *)ud;
    if (!s || !s->win || s->closing) return;
    gtk_widget_set_visible(s->win, TRUE);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(s->win), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    gtk_widget_queue_draw(s->win);
}

static void settings_open_model_studio(SettingsApp *s) {
    if (!s) return;
    GtkApplication *app = s->win ? gtk_window_get_application(GTK_WINDOW(s->win)) : NULL;
    /* Open and attach Model Studio to GtkApplication FIRST so hiding s->win never exits the app! */
    rosie_model_studio_open(app, &s->cfg, on_model_studio_closed, s);
    if (s->win) {
        /* Release Wayland OVERLAY exclusive keyboard grab & hide overlay so Model Studio gets focus! */
        gtk_layer_set_keyboard_mode(GTK_WINDOW(s->win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        gtk_widget_set_visible(s->win, FALSE);
    }
}

static void settings_exec_opt_action(SettingsApp *s, const SettingOpt *opt) {
    if (!s || !opt) return;
    switch (opt->id) {
        case OID_PRIV_VAULT_PRIV:
            settings_open_vault_dir(s, false);
            break;
        case OID_PRIV_VAULT_SHARED:
            settings_open_vault_dir(s, true);
            break;
        case OID_PRIV_VAULT_RECONCILE:
            settings_reconcile_vault_now(s);
            break;
        case OID_PRIV_AUDIT_VERIFY:
            settings_verify_audit_now(s);
            break;
        case OID_PRIV_PANIC_LOCK:
            settings_send_agent_ipc(s, "panic-lock");
            settings_show_toast(s, "Locked", 1.4);
            settings_close(s);
            break;
        case OID_PROF_RENAME:
            settings_profile_rename_begin(s);
            break;
        case OID_PROF_AGENT_PROMPT:
            settings_paste_clip_for(s, CLIP_PASTE_PROF_AGENT_PROMPT);
            break;
        case OID_PROF_ENROLL:
            settings_enroll_start(s);
            break;
        case OID_PROF_REMOVE:
            settings_profile_remove_selected(s);
            break;
        case OID_IOT_MQTT_HOST:
            settings_paste_clip_for(s, CLIP_PASTE_IOT_MQTT_HOST);
            break;
        case OID_IOT_HA_URL:
            settings_paste_clip_for(s, CLIP_PASTE_IOT_HA_URL);
            break;
        case OID_MODEL_STUDIO:
            settings_open_model_studio(s);
            break;
        case OID_IOT_DISCOVER:
            settings_iot_discover_start(s);
            break;
        case OID_BRIDGE_TOKEN:
            settings_copy_bridge_token(s);
            break;
        case OID_MTG_RUN_SUBS:
        case OID_MTG_TRANSCRIBE:
        case OID_MTG_VAULT:
            settings_save_and_apply(s, opt, 1.0);
            settings_close(s);
            break;
        case OID_TTS_TEST:
            settings_save_and_apply(s, opt, 1.0);
            break;
        default:
            settings_save_and_apply(s, opt, 1.0);
            break;
    }
}

static void settings_activate_current_opt(SettingsApp *s, bool is_enter_or_click) {
    if (!s || s->hub_nav.screen != ROSIE_HUB_SCREEN_SETTINGS || s->blur_list.active) return;
    const SettingOpt *opt = current_opt(s);
    if (!opt) return;
    if (opt->kind == OPT_ACTION) {
        settings_exec_opt_action(s, opt);
        return;
    }
    if (opt->kind == OPT_BOOL && is_enter_or_click) {
        settings_step_value(s, +1);
        return;
    }
    if (opt_uses_blur_list(opt->id)) {
        settings_populate_blur_list(s, opt->id, false);
        s->needs_redraw = true;
        return;
    }
    s->editing = true;
    if (opt->id == OID_CAPTIONS) s->cap_row = 0;
    if (opt->id == OID_PAIR_HOST) { s->net_action_msg[0] = '\0'; settings_refresh_pair_qr(s); }
    vox_spring_reset(&s->choice_spring, opt_get_value(s, opt->id));
    sync_mic_meter(s);
}

static void settings_step_value(SettingsApp *s, int dir) {
    const SettingOpt *opt = current_opt(s);
    double cur = opt_get_value(s, opt->id);
    if (opt->kind == OPT_BOOL) {
        settings_save_and_apply(s, opt, cur > 0.5 ? 0.0 : 1.0);
    } else if (opt->kind == OPT_CHOICE) {
        int n = opt_choice_count(s, opt->id);
        int nx = ((int)lrint(cur) + dir + n) % n;
        settings_save_and_apply(s, opt, (double)nx);
    } else {
        double nx = CLAMP(cur + (double)dir * opt->step_v, opt->min_v, opt->max_v);
        settings_save_and_apply(s, opt, nx);
    }
}

static void paint_soft_mist(SettingsApp *s, cairo_t *cr, double cx, double cy, double rx, double ry, double alpha) {
    if (alpha <= 0.01) return;
    const int qw = 256, qh = 128;
    if (!s->mist_surf) {
        s->mist_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, qw, qh);
        cairo_t *mcr = cairo_create(s->mist_surf);
        cairo_translate(mcr, (double)qw * 0.5, (double)qh * 0.5);
        cairo_scale(mcr, (double)qw * 0.5, (double)qh * 0.5);
        cairo_pattern_t *mist = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
        cairo_pattern_add_color_stop_rgba(mist, 0.00, 0.014, 0.018, 0.030, 0.66);
        cairo_pattern_add_color_stop_rgba(mist, 0.44, 0.014, 0.018, 0.030, 0.50);
        cairo_pattern_add_color_stop_rgba(mist, 0.76, 0.014, 0.018, 0.030, 0.18);
        cairo_pattern_add_color_stop_rgba(mist, 1.00, 0.014, 0.018, 0.030, 0.00);
        cairo_set_source(mcr, mist);
        cairo_paint(mcr);
        cairo_pattern_destroy(mist);
        cairo_destroy(mcr);
    }
    cairo_save(cr);
    cairo_translate(cr, cx - rx, cy - ry);
    cairo_scale(cr, (rx * 2.0) / (double)qw, (ry * 2.0) / (double)qh);
    cairo_set_source_surface(cr, s->mist_surf, 0.0, 0.0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint_with_alpha(cr, alpha);
    cairo_restore(cr);
}

static void paint_soft_aura(SettingsApp *s, cairo_t *cr, double cx, double cy, double rx, double ry, VoxRgb ac, double alpha) {
    if (alpha <= 0.01) return;
    const int sz = 64;
    if (!s->aura_mask) {
        s->aura_mask = cairo_image_surface_create(CAIRO_FORMAT_A8, sz, sz);
        cairo_t *acr = cairo_create(s->aura_mask);
        cairo_translate(acr, (double)sz * 0.5, (double)sz * 0.5);
        cairo_scale(acr, (double)sz * 0.5, (double)sz * 0.5);
        cairo_pattern_t *g = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
        cairo_pattern_add_color_stop_rgba(g, 0.00, 1.0, 1.0, 1.0, 0.36);
        cairo_pattern_add_color_stop_rgba(g, 0.45, 1.0, 1.0, 1.0, 0.16);
        cairo_pattern_add_color_stop_rgba(g, 0.80, 1.0, 1.0, 1.0, 0.03);
        cairo_pattern_add_color_stop_rgba(g, 1.00, 1.0, 1.0, 1.0, 0.00);
        cairo_set_source(acr, g);
        cairo_paint(acr);
        cairo_pattern_destroy(g);
        cairo_destroy(acr);
    }
    cairo_save(cr);
    cairo_translate(cr, cx - rx, cy - ry);
    cairo_scale(cr, (rx * 2.0) / (double)sz, (ry * 2.0) / (double)sz);
    cairo_pattern_t *pat = cairo_pattern_create_for_surface(s->aura_mask);
    cairo_pattern_set_filter(pat, CAIRO_FILTER_BILINEAR);
    cairo_set_source_rgba(cr, ac.r, ac.g, ac.b, alpha);
    cairo_mask(cr, pat);
    cairo_pattern_destroy(pat);
    cairo_restore(cr);
}

static void clear_text_cache(SettingsApp *s) {
    for (int i = 0; i < s->text_cache_count; i++) {
        g_clear_pointer(&s->text_cache[i].mask,      cairo_surface_destroy);
        g_clear_pointer(&s->text_cache[i].blur_mask, cairo_surface_destroy);
    }
    s->text_cache_count = 0;
}

static const CachedMask *get_cached_mask(
    SettingsApp *s, const char *text, int size_pt, int weight, double dev_scale
) {
    char key[96];
    snprintf(key, sizeof(key), "%d:%d:%s", size_pt, weight, text);

    for (int i = 0; i < s->text_cache_count; i++) {
        if (strcmp(s->text_cache[i].key, key) == 0 &&
            fabs(s->text_cache[i].scale - dev_scale) < 0.01) {
            return &s->text_cache[i];
        }
    }

    if (s->text_cache_count >= TEXT_CACHE_CAP) {
        clear_text_cache(s);
    }
    CachedMask *cm = &s->text_cache[s->text_cache_count++];
    memset(cm, 0, sizeof(*cm));
    rosie_strlcpy(cm->key, key, sizeof(cm->key));
    cm->scale = dev_scale;

    cairo_surface_t *meas = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    cairo_t *mcr = cairo_create(meas);
    PangoLayout *ly = pango_cairo_create_layout(mcr);
    PangoFontDescription *fd = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans");
    pango_font_description_set_size(fd, size_pt * PANGO_SCALE);
    pango_font_description_set_weight(fd, (PangoWeight)weight);
    pango_layout_set_font_description(ly, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(ly, text, -1);

    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(ly, &pw, &ph);
    cm->w = (double)MAX(1, pw);
    cm->h = (double)MAX(1, ph);

    const double pad = TEXT_CACHE_PAD + 4.0; /* extra 4px headroom so optical blur never clips! */
    int sw = (int)ceil((cm->w + pad * 2.0) * dev_scale);
    int sh = (int)ceil((cm->h + pad * 2.0) * dev_scale);

    cm->mask = cairo_image_surface_create(CAIRO_FORMAT_A8, MAX(1, sw), MAX(1, sh));
    cairo_surface_set_device_scale(cm->mask, dev_scale, dev_scale);
    cairo_t *tcr = cairo_create(cm->mask);
    cairo_move_to(tcr, pad, pad);
    cairo_set_source_rgba(tcr, 1.0, 1.0, 1.0, 1.0);
    pango_cairo_show_layout(tcr, ly);
    cairo_destroy(tcr);

    /* Pre-bake delicate optical depth-of-field twin ONCE (refined 1.6px radius — readable, not muddy!). */
    cm->blur_mask = cairo_image_surface_create(CAIRO_FORMAT_A8, MAX(1, sw), MAX(1, sh));
    cairo_surface_set_device_scale(cm->blur_mask, dev_scale, dev_scale);
    cairo_t *bcr = cairo_create(cm->blur_mask);
    cairo_move_to(bcr, pad, pad);
    cairo_set_source_rgba(bcr, 1.0, 1.0, 1.0, 1.0);
    pango_cairo_show_layout(bcr, ly);
    cairo_destroy(bcr);
    ui_pill_blur_a8_inplace(cm->blur_mask, MAX(1, (int)lrint(1.6 * dev_scale)));

    g_object_unref(ly);
    cairo_destroy(mcr);
    cairo_surface_destroy(meas);
    return cm;
}

/* Subpixel-smooth cached-bitmap text blit with optional horizontal depth-of-field blur (`blur_mix` 0..1)! */
static void draw_text_dof(
    SettingsApp *s, cairo_t *cr, const char *text,
    double x, double cy, int align, /* -1 left, 0 center, +1 right */
    int size_pt, int weight, double scale, double blur_mix,
    double r, double g, double b, double a,
    bool shadow, bool is_moving
) {
    if (!text || !*text || a <= 0.01 || scale <= 0.05) return;

    double sx = 1.0, sy = 1.0;
    cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
    double dev_scale = fmax(1.0, fmax(sx, sy));

    const CachedMask *cm = get_cached_mask(s, text, size_pt, weight, dev_scale);
    if (!cm || !cm->mask) return;

    double bm = CLAMP(blur_mix, 0.0, 1.0);
    bool use_bilinear = is_moving || (fabs(scale - 1.0) > 0.004) || (bm > 0.01);
    double ox = (align == 0) ? (-cm->w * 0.5) : ((align > 0) ? (-cm->w) : 0.0);
    double oy = -cm->h * 0.5;

    if (bm < 0.99) {
        ui_pill_blit_mask_pass(cr, cm->mask, x, cy, ox, oy, scale, r, g, b, a * (1.0 - bm), shadow, use_bilinear);
    }
    if (bm > 0.01 && cm->blur_mask) {
        ui_pill_blit_mask_pass(cr, cm->blur_mask, x, cy, ox, oy, scale, r, g, b, a * bm, shadow && bm < 0.7, true);
    }
}

static void draw_text_smooth(
    SettingsApp *s, cairo_t *cr, const char *text,
    double x, double cy, int align,
    int size_pt, int weight, double scale,
    double r, double g, double b, double a,
    bool shadow, bool is_moving
) {
    draw_text_dof(s, cr, text, x, cy, align, size_pt, weight, scale, 0.0, r, g, b, a, shadow, is_moving);
}

/* Live Contextual Preview 1: 7-dot mini-monitor for HUD -> Position */
static void draw_position_preview(SettingsApp *s, cairo_t *cr, double cx, double cy, VoxPosition pos, VoxRgb ac, double alpha) {
    const double w = 88.0, h = 50.0;
    double x0 = cx - w * 0.5, y0 = cy - h * 0.5;
    draw_rounded_rect(cr, x0, y0, w, h, 9.0);
    cairo_set_source_rgba(cr, 0.04, 0.05, 0.08, 0.58 * alpha);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.16 * alpha);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    const double pts[7][2] = {
        { 0.50, 0.80 }, { 0.18, 0.80 }, { 0.82, 0.80 },
        { 0.50, 0.20 }, { 0.18, 0.20 }, { 0.82, 0.20 },
        { 0.50, 0.50 },
    };
    for (int i = 0; i < 7; i++) {
        double px = x0 + pts[i][0] * w;
        double py = y0 + pts[i][1] * h;
        if ((int)pos == i) {
            paint_soft_aura(s, cr, px, py, 16.0, 11.0, ac, alpha);
            draw_rounded_rect(cr, px - 9.0, py - 2.6, 18.0, 5.2, 2.6);
            cairo_set_source_rgba(cr, ac.r * 0.5 + 0.5, ac.g * 0.5 + 0.5, ac.b * 0.5 + 0.5, 0.98 * alpha);
            cairo_fill(cr);
        } else {
            cairo_arc(cr, px, py, 2.2, 0.0, 2.0 * M_PI);
            cairo_set_source_rgba(cr, 0.85, 0.90, 0.94, 0.30 * alpha);
            cairo_fill(cr);
        }
    }
}

static void cap_tuner_flush_save(SettingsApp *s) {
    if (!s || !s->cap_dirty || !s->config_path) return;
    s->cap_dirty = false;
    char buf[32];
    int mode_i = CLAMP((int)s->cfg.preview_expressive, 0, 2);
    snprintf(buf, sizeof(buf), "\"%s\"", kCapNames[mode_i]);
    rosie_config_write_key(s->config_path, "preview", "expressive_text", buf);
    fmt_toml_double(buf, sizeof(buf), "%.1f", s->cfg.preview_expr_min_px);
    rosie_config_write_key(s->config_path, "preview", "expressive_min_px", buf);
    fmt_toml_double(buf, sizeof(buf), "%.1f", s->cfg.preview_expr_max_px);
    rosie_config_write_key(s->config_path, "preview", "expressive_max_px", buf);
    fmt_toml_double(buf, sizeof(buf), "%.2f", s->cfg.preview_expr_curve);
    rosie_config_write_key(s->config_path, "preview", "expressive_curve", buf);
}

static void cap_tuner_step(SettingsApp *s, int dir) {
    if (!s) return;
    if (s->cap_row == 0) {
        int next = ((int)s->cfg.preview_expressive + dir + 3) % 3;
        s->cfg.preview_expressive = (VoxExpressiveMode)next;
    } else if (s->cap_row == 1) {
        double v = CLAMP(s->cfg.preview_expr_min_px + (double)dir * 1.0, 10.0, 24.0);
        if (v > s->cfg.preview_expr_max_px - 3.0) v = s->cfg.preview_expr_max_px - 3.0;
        s->cfg.preview_expr_min_px = v;
    } else if (s->cap_row == 2) {
        double v = CLAMP(s->cfg.preview_expr_max_px + (double)dir * 1.0, 18.0, 46.0);
        if (v < s->cfg.preview_expr_min_px + 3.0) v = s->cfg.preview_expr_min_px + 3.0;
        s->cfg.preview_expr_max_px = v;
    } else {
        s->cfg.preview_expr_curve = CLAMP(round((s->cfg.preview_expr_curve + (double)dir * 0.1) * 10.0) / 10.0, 0.4, 2.0);
    }
    s->cap_dirty   = true;
    s->cap_save_at = s->anim_time + 0.16;
    s->pill_kick.velocity += 75.0;
}

/* Live Contextual Preview 2: Real baseline-aligned expressive captions demo for HUD -> Captions!
 * Uses the EXACT shared rosie_expressive_px / rosie_expressive_weight math and reacts live to your mic!
 */
static void draw_captions_preview(const SettingsApp *s, cairo_t *cr, double cx, double cy, double alpha) {
    static const char *const kWords[] = { "whisper", "softly,", "speak", "normal,", "SHOUT!" };
    double                   kVol[5]  = { 0.08, 0.16, 0.46, 0.54, 1.00 };
    static const int         kCount   = 5;

    /* Live mic voice reactivity on the middle word ("speak") so you can test with your own voice! */
    if (s->mic_stream && s->meter_spring.value > 0.05) {
        kVol[2] = CLAMP(0.10 + 0.90 * s->meter_spring.value, 0.08, 1.0);
    }

    VoxExpressiveMode mode = s->cfg.preview_expressive;
    double min_px = s->cfg.preview_expr_min_px;
    double max_px = s->cfg.preview_expr_max_px;
    double curve  = s->cfg.preview_expr_curve;

    PangoLayout *lys[5];
    int ws[5], hs[5];
    double bases[5];
    double total_w = 0.0, max_asc = 0.0;

    for (int i = 0; i < kCount; i++) {
        lys[i] = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans");
        pango_layout_set_font_description(lys[i], fd);
        pango_font_description_free(fd);

        if (mode == VOX_EXPR_OFF) {
            g_autofree char *mk = g_strdup_printf("<span size=\"14848\" weight=\"500\">%s</span>", kWords[i]);
            pango_layout_set_markup(lys[i], mk, -1);
        } else if (mode == VOX_EXPR_WORD) {
            double u  = kVol[i];
            double px = rosie_expressive_px(u, min_px, max_px, curve);
            int sz    = (int)lrint(px * 0.75 * 1024.0);
            int wt    = rosie_expressive_weight(u, curve);
            g_autofree char *mk = g_strdup_printf("<span size=\"%d\" weight=\"%d\">%s</span>", sz, wt, kWords[i]);
            pango_layout_set_markup(lys[i], mk, -1);
        } else {
            g_autoptr(GString) mk = g_string_new(NULL);
            size_t len = strlen(kWords[i]);
            for (size_t c = 0; c < len; c++) {
                double t    = (len > 1) ? ((double)c / (double)(len - 1)) : 0.5;
                double arch = sin(t * M_PI);
                double u    = CLAMP(kVol[i] * (0.72 + 0.36 * arch), 0.0, 1.0);
                double px   = rosie_expressive_px(u, min_px, max_px, curve);
                int sz      = (int)lrint(px * 0.75 * 1024.0);
                int wt      = rosie_expressive_weight(u, curve);
                g_string_append_printf(mk, "<span size=\"%d\" weight=\"%d\">%c</span>", sz, wt, kWords[i][c]);
            }
            pango_layout_set_markup(lys[i], mk->str, -1);
        }
        pango_layout_get_pixel_size(lys[i], &ws[i], &hs[i]);
        bases[i] = (double)pango_layout_get_baseline(lys[i]) / (double)PANGO_SCALE;
        if (bases[i] > max_asc) max_asc = bases[i];
        total_w += (double)ws[i] + (i > 0 ? 8.0 : 0.0);
    }

    double cur_x = cx - total_w * 0.5;
    double base_y = cy + max_asc * 0.45;
    for (int i = 0; i < kCount; i++) {
        double wa = (mode == VOX_EXPR_OFF) ? alpha : (alpha * (0.76 + 0.24 * kVol[i]));
        double y  = round(base_y - bases[i]);
        double x  = round(cur_x);
        cairo_move_to(cr, x, y + 1.8);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.72 * wa);
        pango_cairo_show_layout(cr, lys[i]);
        cairo_move_to(cr, x, y);
        cairo_set_source_rgba(cr, 0.98, 0.99, 1.0, wa);
        pango_cairo_show_layout(cr, lys[i]);
        g_object_unref(lys[i]);
        cur_x += (double)ws[i] + 8.0;
    }
}

/* Live Contextual Preview 3: Voice-reactive 22-bar luminous waveform for HUD -> Theme / Glow / Studio!
 * Stays gently alive with a subtle ripple while quiet, and dances dynamically with real PipeWire voice!
 */
static void draw_mini_waveform_preview(
    const SettingsApp *s, cairo_t *cr, double cx, double cy, double alpha
) {
    double vals[SET_VOICE_BARS];
    double vmix = CLAMP(s->meter_spring.value * 2.2, 0.0, 1.0);
    for (int i = 0; i < SET_VOICE_BARS; i++) {
        double env  = sin((double)i / (double)(SET_VOICE_BARS - 1) * M_PI);
        double idle = 0.14 + 0.34 * env * (0.5 + 0.5 * sin(s->anim_time * 3.4 + (double)i * 0.42));
        double live = 0.10 + 0.90 * CLAMP(s->voice_bars[i], 0.0, 1.0) * (0.45 + 0.55 * env);
        vals[i] = idle * (1.0 - vmix) + fmax(idle * 0.35, live) * vmix;
    }
    cairo_save(cr);
    cairo_translate(cr, cx - 108.0, cy - 13.0);
    cairo_push_group(cr);
    vox_render_waveform(cr, 216.0, 26.0, VOX_MODE_RECORDING, false,
                        s->active_lang, s->anim_time, vals, SET_VOICE_BARS, &s->cfg, &s->theme);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, alpha);
    cairo_restore(cr);
}

/* Live Contextual Preview 4: 3 glowing Color Orbs (`Start · Mid · Glow`) for Custom Theme Studio! */
static void draw_custom_color_orbs(
    SettingsApp *s, cairo_t *cr, double cx, double cy, double alpha, bool orbs_focused
) {
    if (alpha <= 0.01) return;
    double lens = s->custom_stop_lens.value;
    bool lens_mov = fabs(s->custom_stop_lens.velocity) > 0.02 || fabs((double)s->custom_stop - lens) > 0.002;
    const double spacing = 78.0;

    for (int i = 0; i < 3; i++) {
        double delta = (double)i - lens;
        double mag   = exp(-delta * delta * 1.4);
        double ox    = cx + ((double)i - 1.0) * spacing;
        VoxRgb c     = hsl_to_rgb(s->custom_h[i], s->custom_s[i], s->custom_l[i]);

        double r = 7.5 + (orbs_focused ? 4.8 : 3.2) * mag;
        double a = (0.55 + 0.45 * mag) * alpha;

        paint_soft_aura(s, cr, ox, cy, 24.0 + 10.0 * mag, 20.0 + 8.0 * mag, c, a * (0.85 + 0.35 * mag));

        /* Crisp orb fill + subtle luminous rim */
        cairo_arc(cr, ox, cy, r, 0.0, 2.0 * M_PI);
        cairo_set_source_rgba(cr, c.r, c.g, c.b, 0.96 * a);
        cairo_fill(cr);

        if (mag > 0.25) {
            cairo_arc(cr, ox, cy, r + (orbs_focused ? 3.0 : 2.0), 0.0, 2.0 * M_PI);
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (orbs_focused ? 0.85 : 0.42) * mag * alpha);
            cairo_set_line_width(cr, orbs_focused ? 1.8 : 1.2);
            cairo_stroke(cr);
        }

        draw_text_smooth(s, cr, kStopLabels[i], ox, cy + r + 11.0, 0, 9, 600,
                         0.90 + 0.14 * mag,
                         0.88 + 0.12 * mag, 0.91 + 0.09 * mag, 0.95 + 0.05 * mag,
                         (0.48 + 0.52 * mag) * alpha, true, lens_mov);
    }
}

/* Draw INSIDE the ONE single frosted smoked-obsidian pill:
 *  - Browse Mode (edit_spring ~ 0): pure floating category typography with proportional edge-to-edge
 *    spacing + silky macOS Dock magnification wave + clipped bottom-edge glow blooming in place!
 *  - Edit Mode   (edit_spring ~ 1): pill ITSELF morphs into live slider / PipeWire dB bar / choice strip
 *    / full-spectrum real-time Custom Theme HSL studio!
 */
static void on_draw_rail(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer ud) {
    (void)area;
    SettingsApp *s = (SettingsApp *)ud;
    double ep = CLAMP(s->enter_spring.value, 0.0, 1.0);
    if (ep <= 0.01) return;

    VoxRgb cols[3];
    vox_render_resolve_palette_for_lang(&s->cfg, &s->theme, s->active_lang, cols);
    VoxRgb ac = {
        CLAMP(cols[2].r * 0.72 + 0.28, 0.0, 1.0),
        CLAMP(cols[2].g * 0.72 + 0.28, 0.0, 1.0),
        CLAMP(cols[2].b * 0.72 + 0.28, 0.0, 1.0),
    };

    double ed = CLAMP(s->edit_spring.value, 0.0, 1.0);
    double hs = CLAMP(s->hub_spring.value, 0.0, 1.0); /* 0.0 = Hub Home, 1.0 = Settings */
    double cy = (double)height * 0.5;

    /* 0B. INLINE PROFILE RENAME INSIDE THE MORPHED PILL (M76) */
    if (s->rename_active) {
        cairo_save(cr);
        draw_rounded_rect(cr, 0.0, 0.0, (double)width, (double)height, (double)height * 0.5);
        cairo_clip(cr);
        paint_soft_aura(s, cr, (double)width * 0.5, (double)height + 2.0,
                        (double)width * 0.42, 24.0, cols[0], ep * 0.72);
        cairo_restore(cr);

        draw_text_smooth(s, cr, "Rename", 20.0, cy, -1, 11, 600, 1.0,
                         0.78, 0.84, 0.94, ep * 0.85, false, true);
        char edit_disp[80];
        bool blink = (((int)(s->anim_time * 2.2)) & 1) == 0;
        snprintf(edit_disp, sizeof(edit_disp), "%s%s",
                 s->rename_buf[0] ? s->rename_buf : "Type name…",
                 blink ? "|" : " ");
        draw_text_smooth(s, cr, edit_disp, (double)width * 0.5, cy, 0, 12, 700, 1.0,
                         s->rename_buf[0] ? 0.99 : 0.62,
                         s->rename_buf[0] ? 0.99 : 0.68,
                         s->rename_buf[0] ? 1.00 : 0.78,
                         ep, false, true);
        draw_text_smooth(s, cr, "Enter · Esc", (double)width - 18.0, cy, +1, 10, 600, 1.0,
                         ac.r, ac.g, ac.b, ep * 0.92, false, true);
        return;
    }

    /* 0. LIVE 5-SECOND MIC VOICE ENROLLMENT INSIDE THE MORPHED PILL */
    if (s->enroll_active) {
        size_t pcm_len = 0u;
        char target_nm[64] = "You";
        g_mutex_lock(&s->enroll_mu);
        pcm_len = s->enroll_pcm_len;
        rosie_strlcpy(target_nm, s->enroll_target_name, sizeof(target_nm));
        g_mutex_unlock(&s->enroll_mu);

        double prog = CLAMP((double)pcm_len / (double)SET_ENROLL_TARGET_SAMPLES, 0.0, 1.0);
        double rem_s = fmax(0.0, SET_ENROLL_SECS * (1.0 - prog));

        cairo_save(cr);
        draw_rounded_rect(cr, 0.0, 0.0, (double)width, (double)height, (double)height * 0.5);
        cairo_clip(cr);
        paint_soft_aura(s, cr, (double)width * 0.5, (double)height + 2.0,
                        (double)width * 0.44, 26.0, cols[0], ep * 0.80);
        cairo_restore(cr);

        char left_lbl[64];
        if (s->enroll_saving) {
            snprintf(left_lbl, sizeof(left_lbl), "Enrolling %.16s…", target_nm);
        } else {
            snprintf(left_lbl, sizeof(left_lbl), "Speak · %.14s", target_nm);
        }
        draw_text_smooth(s, cr, left_lbl, 20.0, cy, -1, 11, 600, 1.0,
                         0.98, 0.99, 1.0, ep, false, true);

        char right_lbl[32];
        if (s->enroll_saving) {
            snprintf(right_lbl, sizeof(right_lbl), "Saving…");
        } else {
            snprintf(right_lbl, sizeof(right_lbl), "%.1fs · Esc", rem_s);
        }
        draw_text_smooth(s, cr, right_lbl, (double)width - 18.0, cy, +1, 10, 700, 1.0,
                         ac.r, ac.g, ac.b, ep, false, true);

        /* Center: smooth 18-bar live voice meter + thin progress track */
        double bx0 = 148.0;
        double bw  = (double)width - 252.0;
        if (bw > 60.0) {
            const int nbars = 18;
            double step = bw / (double)nbars;
            for (int b = 0; b < nbars; b++) {
                int vi = CLAMP((b * SET_VOICE_BARS) / nbars, 0, SET_VOICE_BARS - 1);
                double env = sin(((double)b + 0.5) / (double)nbars * M_PI);
                double lv = s->enroll_saving
                    ? (0.25 + 0.35 * env * (0.5 + 0.5 * sin(s->anim_time * 6.0 + (double)b * 0.45)))
                    : CLAMP(0.14 + 0.86 * s->voice_bars[vi] * (0.5 + 0.5 * env), 0.14, 1.0);
                double bh = 4.0 + lv * 18.0;
                double bx = bx0 + (double)b * step + step * 0.25;
                double bfrac = (double)(b + 1) / (double)nbars;
                bool lit = (bfrac <= prog) || s->enroll_saving;
                draw_rounded_rect(cr, bx, cy - bh * 0.5, fmax(2.2, step * 0.48), bh, 1.6);
                if (lit) {
                    cairo_set_source_rgba(cr, ac.r, ac.g, ac.b, 0.94 * ep);
                } else {
                    cairo_set_source_rgba(cr, 0.84, 0.88, 0.94, 0.34 * ep);
                }
                cairo_fill(cr);
            }
        }
        return;
    }

    /* 0A. FLOATING OPTICAL-BLUR LIST MODAL: Completely decoupled from s->editing & current_opt(s)! */
    if (s->blur_list.active || s->blur_list.open_spring.value > 0.05) {
        double ba = s->blur_list.active ? ep : (CLAMP(s->blur_list.open_spring.value, 0.0, 1.0) * ep);
        const char *bl_lbl = settings_blur_list_pill_title(s->blur_list_opt);
        paint_soft_aura(s, cr, (double)width * 0.5, cy, 72.0, 16.0, ac, ba * 0.50);
        draw_text_smooth(s, cr, bl_lbl, (double)width * 0.5, cy, 0, 12, 600, 1.0,
                         0.94, 0.97, 1.0, ba, false, false);
        return;
    }

    double hub_a = (1.0 - hs) * (1.0 - ed);
    double br    = hs * (1.0 - ed);

    bool ed_moving  = fabs(s->edit_spring.velocity) > 0.02 ||
                      fabs(((s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS && s->editing) ? 1.0 : 0.0) - s->edit_spring.value) > 0.002;
    bool hs_moving  = fabs(s->hub_spring.velocity) > 0.02 ||
                      fabs(((s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS) ? 1.0 : 0.0) - hs) > 0.002;
    bool ch_moving  = fabs(s->choice_spring.velocity) > 0.02;

    double foc = CLAMP(s->focus_spring.value, 0.0, 1.0); /* 0 = rail focused, 1 = options focused */
    double rail_hi = 1.0 - 0.30 * foc;
    bool foc_moving = fabs(s->focus_spring.velocity) > 0.02;

    /* 0B. HUB HOME PILL: 5 uncrowded Game-Style pillars (`Chat · Meeting · Vault · Profiles · Settings`) */
    if (hub_a > 0.01) {
        double sx = 1.0, sy = 1.0;
        cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
        double dev_scale = fmax(1.0, fmax(sx, sy));

        int p_count = (int)ROSIE_HUB_PILLAR_COUNT;
        double lens = s->hub_pillar_lens.value;
        bool lens_mov = fabs(s->hub_pillar_lens.velocity) > 0.008 ||
                        fabs((double)s->hub_nav.selected_pillar - lens) > 0.001;
        double dock_k = 1.0 - 0.35 * foc;

        double scs[ROSIE_HUB_PILLAR_COUNT];
        double mags[ROSIE_HUB_PILLAR_COUNT];
        double vis_w[ROSIE_HUB_PILLAR_COUNT];
        double sum_w = 0.0;
        for (int i = 0; i < p_count; i++) {
            const RosieHubPillarMeta *pm = rosie_hub_pillar_meta((RosieHubPillar)i);
            const CachedMask *cm = get_cached_mask(s, pm->label, 12, 600, dev_scale);
            double bw = cm ? cm->w : 56.0;
            double delta = (double)i - lens;
            mags[i]  = exp(-delta * delta * 1.15);
            scs[i]   = 0.90 + (0.16 + 0.12 * dock_k) * mags[i];
            vis_w[i] = bw * scs[i];
            sum_w   += vis_w[i];
        }

        double pad_x = 34.0;
        double gap   = (p_count > 1) ? (((double)width - pad_x * 2.0 - sum_w) / (double)(p_count - 1)) : 0.0;
        if (gap < 14.0 && p_count > 1) {
            gap   = 14.0;
            pad_x = ((double)width - (sum_w + gap * (double)(p_count - 1))) * 0.5;
        }
        double cur_x = pad_x;
        for (int i = 0; i < p_count; i++) {
            s->hub_slot_cx[i] = cur_x + vis_w[i] * 0.5;
            cur_x += vis_w[i] + gap;
        }

        cairo_save(cr);
        draw_rounded_rect(cr, 0.0, 0.0, (double)width, (double)height, (double)height * 0.5);
        cairo_clip(cr);
        for (int i = 0; i < p_count; i++) {
            double gw = CLAMP(s->hub_pillar_glow[i].value, 0.0, 1.0);
            if (gw <= 0.01) continue;
            double ga = gw * rail_hi * hub_a * ep;
            double gw_rx = fmax(38.0, vis_w[i] * 0.66 + 14.0);
            paint_soft_aura(s, cr, s->hub_slot_cx[i], (double)height + 2.0, gw_rx + 14.0, 26.0, cols[0], ga * 0.95);
            paint_soft_aura(s, cr, s->hub_slot_cx[i], (double)height + 2.0, gw_rx * 0.72, 15.0, ac,      ga * 1.05);
        }
        cairo_restore(cr);

        for (int i = 0; i < p_count; i++) {
            const RosieHubPillarMeta *pm = rosie_hub_pillar_meta((RosieHubPillar)i);
            double gw     = CLAMP(s->hub_pillar_glow[i].value, 0.0, 1.0);
            bool g_moving = fabs(s->hub_pillar_glow[i].velocity) > 0.01;
            double a  = (0.40 + 0.60 * gw) * rail_hi * hub_a * ep;
            double tr = 0.88 + 0.12 * gw;
            double tg = 0.91 + 0.09 * gw;
            double tb = 0.95 + 0.05 * gw;
            draw_text_smooth(s, cr, pm->label, s->hub_slot_cx[i], cy - 1.4 * mags[i] * dock_k,
                             0, 12, 600, scs[i], tr, tg, tb, a, false,
                             g_moving || lens_mov || hs_moving || ed_moving || foc_moving);
        }
    }

    /* 1. SETTINGS BROWSE RAIL: Dual-Scope proportional spacing + silky macOS Dock wave + right-edge scope badge! */
    if (br > 0.01) {
        double sx = 1.0, sy = 1.0;
        cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
        double dev_scale = fmax(1.0, fmax(sx, sy));

        int sc_start  = scope_cat_start(s->scope);
        int sc_count  = scope_cat_count(s->scope);
        int local_cur = CLAMP(s->cat_idx - sc_start, 0, sc_count - 1);

        double lens   = s->cat_lens.value;
        bool lens_mov = fabs(s->cat_lens.velocity) > 0.008 || fabs((double)local_cur - lens) > 0.001;
        double dock_k = 1.0 - 0.35 * foc; /* stronger Dock magnification when rail has focus */

        /* Reserve clean right-side slot for the `[System ⇥]` / `[Rosie ⇥]` scope switcher! */
        const char *scope_lbl = (s->scope == 0) ? "System ⇥" : "Rosie ⇥";
        const CachedMask *scm = get_cached_mask(s, scope_lbl, 10, 600, dev_scale);
        double scope_slot_w = (scm ? scm->w : 64.0) + 28.0;
        double rail_w       = (double)width - scope_slot_w - 6.0;
        s->scope_btn_x0     = rail_w;

        double scs[SET_CAT_COUNT];
        double mags[SET_CAT_COUNT];
        double vis_w[SET_CAT_COUNT];
        double sum_w = 0.0;
        for (int li = 0; li < sc_count; li++) {
            int gi = sc_start + li;
            const CachedMask *cm = get_cached_mask(s, kCategories[gi].name, 12, 600, dev_scale);
            double bw    = cm ? cm->w : 50.0;
            double delta = (double)li - lens;
            mags[li]  = exp(-delta * delta * 1.15);
            scs[li]   = 0.88 + (0.16 + 0.12 * dock_k) * mags[li];
            vis_w[li] = bw * scs[li];
            sum_w    += vis_w[li];
        }

        double pad_x = 24.0;
        double gap   = (sc_count > 1) ? ((rail_w - pad_x * 2.0 - sum_w) / (double)(sc_count - 1)) : 0.0;
        if (gap < 10.0 && sc_count > 1) {
            gap   = 10.0;
            pad_x = (rail_w - (sum_w + gap * (double)(sc_count - 1))) * 0.5;
        }
        double cur_x = pad_x;
        for (int li = 0; li < sc_count; li++) {
            int gi = sc_start + li;
            s->cat_slot_cx[gi] = cur_x + vis_w[li] * 0.5;
            cur_x += vis_w[li] + gap;
        }

        cairo_save(cr);
        draw_rounded_rect(cr, 0.0, 0.0, (double)width, (double)height, (double)height * 0.5);
        cairo_clip(cr);

        for (int li = 0; li < sc_count; li++) {
            int gi = sc_start + li;
            double gw = CLAMP(s->cat_glow[gi].value, 0.0, 1.0);
            if (gw <= 0.01) continue;

            double ga = gw * rail_hi * br * ep;
            double gw_rx = fmax(34.0, vis_w[li] * 0.62 + 12.0);
            paint_soft_aura(s, cr, s->cat_slot_cx[gi], (double)height + 2.0, gw_rx + 14.0, 26.0, cols[0], ga * 0.95);
            paint_soft_aura(s, cr, s->cat_slot_cx[gi], (double)height + 2.0, gw_rx * 0.72, 15.0, ac,      ga * 1.05);
        }
        cairo_restore(cr);

        for (int li = 0; li < sc_count; li++) {
            int gi = sc_start + li;
            double gw       = CLAMP(s->cat_glow[gi].value, 0.0, 1.0);
            bool g_moving   = fabs(s->cat_glow[gi].velocity) > 0.01;
            double a  = (0.38 + 0.62 * gw) * rail_hi * br * ep;
            double tr = 0.88 + 0.12 * gw;
            double tg = 0.91 + 0.09 * gw;
            double tb = 0.95 + 0.05 * gw;
            draw_text_smooth(s, cr, kCategories[gi].name, s->cat_slot_cx[gi], cy - 1.4 * mags[li] * dock_k,
                             0, 12, 600, scs[li], tr, tg, tb, a, false,
                             g_moving || lens_mov || ed_moving || foc_moving);
        }

        /* Sleek 1px hairline separator + interactive Scope Switcher (`System ⇥` / `Rosie ⇥`) */
        double div_x = round(rail_w) + 0.5;
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.14 * br * ep);
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, div_x, 12.0);
        cairo_line_to(cr, div_x, (double)height - 12.0);
        cairo_stroke(cr);

        double badge_cx = rail_w + ((double)width - rail_w) * 0.5 - 3.0;
        if (s->scope == 1) {
            paint_soft_aura(s, cr, badge_cx, cy, 34.0, 14.0, ac, 0.45 * br * ep);
        }
        draw_text_smooth(s, cr, scope_lbl, badge_cx, cy, 0, 10, 600, 1.0,
                         (s->scope == 1) ? ac.r : 0.78,
                         (s->scope == 1) ? ac.g : 0.83,
                         (s->scope == 1) ? ac.b : 0.90,
                         (s->scope == 1 ? 0.92 : 0.62) * br * ep, false, ed_moving);
    }

    /* 2. EDIT MODE INSIDE THE MORPHED PILL (ONLY when on Settings screen & BlurList is inactive!) */
    if (ed > 0.01 && s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS && !s->blur_list.active) {
        const SettingOpt *opt = current_opt(s);
        double st = CLAMP(s->custom_studio_spring.value, 0.0, 1.0);
        double ea = ed * ep;
        bool st_moving = fabs(s->custom_studio_spring.velocity) > 0.02 ||
                         fabs((s->custom_studio ? 1.0 : 0.0) - st) > 0.002;

        /* 2A. Real-Time Custom Theme HSL Studio inside the morphed pill! */
        if (st > 0.01 && opt->id == OID_THEME) {
            double sa = ea * st;
            int si    = CLAMP(s->custom_stop, 0, 2);
            int ch    = CLAMP(s->custom_row, 0, 2); /* when row == 3 (orbs), show Hue subtly */
            bool pill_active = (s->custom_row < 3);
            double dim = pill_active ? 1.0 : 0.52;

            VoxRgb cur_rgb = hsl_to_rgb(s->custom_h[si], s->custom_s[si], s->custom_l[si]);
            char hex_buf[16];
            rgb_to_hex(cur_rgb, hex_buf);
            for (int k = 1; k < 7; k++) {
                if (hex_buf[k] >= 'a' && hex_buf[k] <= 'f') hex_buf[k] = (char)(hex_buf[k] - 'a' + 'A');
            }

            /* Left: 3 tiny vertical channel indicator dots + active channel name (Hue / Sat / Light) */
            for (int r = 0; r < 3; r++) {
                double dy = cy + ((double)r - 1.0) * 6.5;
                bool active_r = (pill_active && s->custom_row == r);
                cairo_arc(cr, 18.0, dy, active_r ? 2.4 : 1.5, 0.0, 2.0 * M_PI);
                cairo_set_source_rgba(cr, active_r ? cur_rgb.r * 0.4 + 0.6 : 0.78,
                                          active_r ? cur_rgb.g * 0.4 + 0.6 : 0.84,
                                          active_r ? cur_rgb.b * 0.4 + 0.6 : 0.90,
                                          (active_r ? 0.95 : 0.30) * sa);
                cairo_fill(cr);
            }
            draw_text_smooth(s, cr, kChanLabels[ch], 30.0, cy, -1, 11, 600, 1.0,
                             0.96, 0.98, 1.0, sa * dim, false, st_moving || ed_moving);

            /* Right: live uppercase #RRGGBB hex code tinted with the live color */
            draw_text_smooth(s, cr, hex_buf, (double)width - 18.0, cy, +1, 10, 700, 1.0,
                             cur_rgb.r * 0.45 + 0.55, cur_rgb.g * 0.45 + 0.55, cur_rgb.b * 0.45 + 0.55,
                             sa * (0.75 + 0.25 * dim), false, st_moving || ed_moving);

            /* Center: Full-spectrum HSL gradient bar */
            double tx0 = 84.0;
            double tw  = (double)width - 178.0;
            if (tw < 100.0) tw = 100.0;

            cairo_pattern_t *grad = cairo_pattern_create_linear(tx0, 0.0, tx0 + tw, 0.0);
            double frac = 0.0;
            if (ch == 0) {
                /* Silky 12-stop Hue rainbow at current saturation & lightness */
                for (int k = 0; k <= 12; k++) {
                    double t = (double)k / 12.0;
                    VoxRgb rc = hsl_to_rgb(t * 360.0, fmax(0.55, s->custom_s[si]), CLAMP(s->custom_l[si], 0.38, 0.65));
                    cairo_pattern_add_color_stop_rgba(grad, t, rc.r, rc.g, rc.b, 0.95 * sa * dim);
                }
                frac = CLAMP(s->custom_h[si] / 360.0, 0.0, 1.0);
            } else if (ch == 1) {
                /* Saturation: desaturated grey -> vivid hue */
                VoxRgb c0 = hsl_to_rgb(s->custom_h[si], 0.0, s->custom_l[si]);
                VoxRgb c1 = hsl_to_rgb(s->custom_h[si], 1.0, s->custom_l[si]);
                cairo_pattern_add_color_stop_rgba(grad, 0.0, c0.r, c0.g, c0.b, 0.90 * sa * dim);
                cairo_pattern_add_color_stop_rgba(grad, 1.0, c1.r, c1.g, c1.b, 0.98 * sa * dim);
                frac = CLAMP(s->custom_s[si], 0.0, 1.0);
            } else {
                /* Lightness: deep rich -> luminous bright */
                VoxRgb c0 = hsl_to_rgb(s->custom_h[si], s->custom_s[si], 0.20);
                VoxRgb c1 = hsl_to_rgb(s->custom_h[si], s->custom_s[si], 0.52);
                VoxRgb c2 = hsl_to_rgb(s->custom_h[si], s->custom_s[si], 0.85);
                cairo_pattern_add_color_stop_rgba(grad, 0.0, c0.r, c0.g, c0.b, 0.94 * sa * dim);
                cairo_pattern_add_color_stop_rgba(grad, 0.5, c1.r, c1.g, c1.b, 0.98 * sa * dim);
                cairo_pattern_add_color_stop_rgba(grad, 1.0, c2.r, c2.g, c2.b, 0.98 * sa * dim);
                frac = CLAMP((s->custom_l[si] - 0.20) / 0.65, 0.0, 1.0);
            }

            draw_rounded_rect(cr, tx0, cy - 3.5, tw, 7.0, 3.5);
            cairo_set_source(cr, grad);
            cairo_fill(cr);
            cairo_pattern_destroy(grad);

            /* Glowing color-filled thumb orb */
            double thumb_x = tx0 + tw * frac;
            paint_soft_aura(s, cr, thumb_x, cy, 20.0, 16.0, cur_rgb, sa * (0.65 + 0.35 * dim));
            cairo_arc(cr, thumb_x, cy, pill_active ? 6.8 : 5.4, 0.0, 2.0 * M_PI);
            cairo_set_source_rgba(cr, cur_rgb.r, cur_rgb.g, cur_rgb.b, sa);
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (pill_active ? 0.96 : 0.60) * sa);
            cairo_set_line_width(cr, 2.0);
            cairo_stroke(cr);
        }

        double non_st = (opt->id == OID_THEME) ? (1.0 - st) : 1.0;
        double ea_std = ea * non_st;

        if (ea_std > 0.01 && opt->kind == OPT_SHORTCUT) {
            double pulse = 0.65 + 0.35 * sin(s->anim_time * 4.5);
            cairo_save(cr);
            draw_rounded_rect(cr, 0.0, 0.0, (double)width, (double)height, (double)height * 0.5);
            cairo_clip(cr);
            paint_soft_aura(s, cr, (double)width * 0.5, (double)height + 2.0,
                            (double)width * 0.42, 26.0, cols[0], ea_std * 0.72 * pulse);
            cairo_restore(cr);

            char cur_sc[64];
            opt_format_value(s, opt, cur_sc, sizeof(cur_sc));
            draw_text_smooth(s, cr, "Press shortcut…", 22.0, cy, -1, 11, 600, 1.0,
                             0.98, 0.99, 1.0, ea_std, false, ed_moving);
            draw_text_smooth(s, cr, cur_sc, (double)width * 0.56, cy, 0, 11, 700, 1.0,
                             ac.r, ac.g, ac.b, ea_std, false, ed_moving);
            draw_text_smooth(s, cr, "Bksp clear · Esc", (double)width - 20.0, cy, +1, 9, 500, 1.0,
                             0.74, 0.78, 0.85, ea_std * 0.70, false, ed_moving);
        }

        if (ea_std > 0.01 && opt->kind == OPT_SLIDER) {
            double v    = opt_get_value(s, opt->id);
            double frac = CLAMP((v - opt->min_v) / (opt->max_v - opt->min_v), 0.0, 1.0);

            /* Left: crisp option label */
            draw_text_smooth(s, cr, opt->label, 20.0, cy, -1, 11, 600, 1.0,
                             0.96, 0.98, 1.0, ea_std, false, ed_moving);

            /* Right: crisp live numeric value */
            char vbuf[48];
            opt_format_value(s, opt, vbuf, sizeof(vbuf));
            draw_text_smooth(s, cr, vbuf, (double)width - 20.0, cy, +1, 11, 700, 1.0,
                             ac.r, ac.g, ac.b, ea_std, false, ed_moving);

            /* Center: hairline luminous track (+ live PipeWire mic dB fill for Audio!) */
            double tx0 = 128.0;
            double tw  = (double)width - 216.0;
            if (tw < 90.0) tw = 90.0;

            draw_rounded_rect(cr, tx0, cy - 2.5, tw, 5.0, 2.5);
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.14 * ea_std);
            cairo_fill(cr);

            if (opt->uses_mic_meter) {
                double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
                double live_f  = CLAMP((live_db - opt->min_v) / (opt->max_v - opt->min_v), 0.0, 1.0);
                bool above_gate = (live_db >= s->cfg.audio_noise_gate_db);
                if (live_f > 0.01) {
                    draw_rounded_rect(cr, tx0, cy - 3.0, tw * live_f, 6.0, 3.0);
                    if (above_gate) cairo_set_source_rgba(cr, ac.r, ac.g, ac.b, 0.92 * ea_std);
                    else            cairo_set_source_rgba(cr, 0.64, 0.72, 0.80, 0.44 * ea_std);
                    cairo_fill(cr);
                }
            } else {
                cairo_pattern_t *fg = cairo_pattern_create_linear(tx0, 0.0, tx0 + tw, 0.0);
                cairo_pattern_add_color_stop_rgba(fg, 0.0, cols[0].r, cols[0].g, cols[0].b, 0.92 * ea_std);
                cairo_pattern_add_color_stop_rgba(fg, 0.5, cols[1].r, cols[1].g, cols[1].b, 0.96 * ea_std);
                cairo_pattern_add_color_stop_rgba(fg, 1.0, cols[2].r, cols[2].g, cols[2].b, 1.00 * ea_std);
                draw_rounded_rect(cr, tx0, cy - 2.5, fmax(5.0, tw * frac), 5.0, 2.5);
                cairo_set_source(cr, fg);
                cairo_fill(cr);
                cairo_pattern_destroy(fg);
            }

            /* Glowing thumb orb */
            double thumb_x = tx0 + tw * frac;
            paint_soft_aura(s, cr, thumb_x, cy, 18.0, 14.0, ac, ea_std);
            cairo_arc(cr, thumb_x, cy, 5.5, 0.0, 2.0 * M_PI);
            cairo_set_source_rgba(cr, 0.99, 0.99, 1.0, ea_std);
            cairo_fill(cr);

        } else if (ea_std > 0.01 && opt->id == OID_POSITION) {
            /* Spatial 2D Position editor: show crisp active anchor + subtle directional arrows inside pill */
            const char *pname = kPosLabels[CLAMP((int)s->cfg.position, 0, 6)];
            double mid_x = (double)width * 0.5;
            cairo_save(cr);
            draw_rounded_rect(cr, 0.0, 0.0, (double)width, (double)height, (double)height * 0.5);
            cairo_clip(cr);
            paint_soft_aura(s, cr, mid_x, (double)height + 2.0, 56.0, 26.0, cols[0], ea_std * 0.90);
            paint_soft_aura(s, cr, mid_x, (double)height + 2.0, 32.0, 15.0, ac,      ea_std * 1.00);
            cairo_restore(cr);
            draw_text_smooth(s, cr, pname, mid_x, cy, 0, 12, 700, 1.0,
                             0.98, 0.99, 1.0, ea_std, false, ed_moving);

        } else if (ea_std > 0.01 && opt->id == OID_CAPTIONS) {
            /* Interactive Voice-Mapping Tuner inside the single pill (↑/↓: Style / Min / Max / Curve, ←/→: tune!) */
            int cr_i = CLAMP(s->cap_row, 0, 3);

            /* Left: 4 tiny vertical row dots + active parameter label */
            for (int r = 0; r < 4; r++) {
                double dy = cy + ((double)r - 1.5) * 5.2;
                bool active_r = (r == cr_i);
                cairo_arc(cr, 18.0, dy, active_r ? 2.2 : 1.3, 0.0, 2.0 * M_PI);
                cairo_set_source_rgba(cr, active_r ? ac.r * 0.4 + 0.6 : 0.78,
                                          active_r ? ac.g * 0.4 + 0.6 : 0.84,
                                          active_r ? ac.b * 0.4 + 0.6 : 0.90,
                                          (active_r ? 0.96 : 0.30) * ea_std);
                cairo_fill(cr);
            }
            draw_text_smooth(s, cr, kCapRowLabels[cr_i], 30.0, cy, -1, 11, 600, 1.0,
                             0.96, 0.98, 1.0, ea_std, false, ed_moving);

            char vbuf[32];
            if (cr_i == 0) {
                snprintf(vbuf, sizeof(vbuf), "%s", kCapLabels[CLAMP((int)s->cfg.preview_expressive, 0, 2)]);
            } else if (cr_i == 1) {
                snprintf(vbuf, sizeof(vbuf), "%.0f px", s->cfg.preview_expr_min_px);
            } else if (cr_i == 2) {
                snprintf(vbuf, sizeof(vbuf), "%.0f px", s->cfg.preview_expr_max_px);
            } else {
                snprintf(vbuf, sizeof(vbuf), "%.1f×", s->cfg.preview_expr_curve);
            }
            draw_text_smooth(s, cr, vbuf, (double)width - 18.0, cy, +1, 11, 700, 1.0,
                             ac.r, ac.g, ac.b, ea_std, false, ed_moving);

            double tx0 = 92.0;
            double tw  = (double)width - 184.0;
            if (tw < 90.0) tw = 90.0;

            if (cr_i == 0) {
                /* 3 crisp inline mode pills/labels across center */
                int cur_m = CLAMP((int)s->cfg.preview_expressive, 0, 2);
                for (int i = 0; i < 3; i++) {
                    double ix = tx0 + ((double)i + 0.5) * (tw / 3.0);
                    bool sel = (i == cur_m);
                    if (sel) paint_soft_aura(s, cr, ix, cy, 34.0, 14.0, ac, ea_std * 0.90);
                    draw_text_smooth(s, cr, kCapLabels[i], ix, cy, 0, 11, sel ? 700 : 500,
                                     sel ? 1.02 : 0.90,
                                     sel ? (0.85 + 0.15 * ac.r) : 0.78,
                                     sel ? (0.90 + 0.10 * ac.g) : 0.83,
                                     sel ? (0.95 + 0.05 * ac.b) : 0.88,
                                     ea_std * (sel ? 1.0 : 0.52), false, ed_moving);
                }
            } else {
                double frac = (cr_i == 1)
                    ? CLAMP((s->cfg.preview_expr_min_px - 10.0) / 14.0, 0.0, 1.0)
                    : ((cr_i == 2)
                        ? CLAMP((s->cfg.preview_expr_max_px - 18.0) / 28.0, 0.0, 1.0)
                        : CLAMP((s->cfg.preview_expr_curve  - 0.4)  / 1.6,  0.0, 1.0));
                draw_rounded_rect(cr, tx0, cy - 2.5, tw, 5.0, 2.5);
                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.14 * ea_std);
                cairo_fill(cr);

                cairo_pattern_t *fg = cairo_pattern_create_linear(tx0, 0.0, tx0 + tw, 0.0);
                cairo_pattern_add_color_stop_rgba(fg, 0.0, cols[0].r, cols[0].g, cols[0].b, 0.92 * ea_std);
                cairo_pattern_add_color_stop_rgba(fg, 0.5, cols[1].r, cols[1].g, cols[1].b, 0.96 * ea_std);
                cairo_pattern_add_color_stop_rgba(fg, 1.0, cols[2].r, cols[2].g, cols[2].b, 1.00 * ea_std);
                draw_rounded_rect(cr, tx0, cy - 2.5, fmax(5.0, tw * frac), 5.0, 2.5);
                cairo_set_source(cr, fg);
                cairo_fill(cr);
                cairo_pattern_destroy(fg);

                double thumb_x = tx0 + tw * frac;
                paint_soft_aura(s, cr, thumb_x, cy, 18.0, 14.0, ac, ea_std);
                cairo_arc(cr, thumb_x, cy, 5.5, 0.0, 2.0 * M_PI);
                cairo_set_source_rgba(cr, 0.99, 0.99, 1.0, ea_std);
                cairo_fill(cr);
            }

        } else if (ea_std > 0.01 && opt_uses_blur_list(opt->id)) {
            /* Pill shows ONLY the clean setting name — never duplicates the list item above it */
            const char *bl_lbl = settings_blur_list_pill_title(opt->id);
            paint_soft_aura(s, cr, (double)width * 0.5, cy, 72.0, 16.0, ac, ea_std * 0.50);
            draw_text_smooth(s, cr, bl_lbl, (double)width * 0.5, cy, 0, 12, 600, 1.0,
                             0.94, 0.97, 1.0, ea_std, false, ed_moving);
        } else if (ea_std > 0.01) {
            /* Choices & Booleans gliding horizontally inside the morphed frosted pill! */
            int n = opt_choice_count(s, opt->id);
            double cur = s->choice_spring.value;
            double mid_x = (double)width * 0.5;

            paint_soft_aura(s, cr, mid_x, cy, 56.0, 17.0, ac, ea_std);

            for (int i = 0; i < n; i++) {
                double rel = (double)i - cur;
                double d   = fabs(rel);
                if (d > 2.4) continue;
                double cx = mid_x + rel * SET_CHOICE_SPACING;
                if (cx < 26.0 || cx > (double)width - 26.0) continue;
                double edge_fade = CLAMP(fmin(cx - 18.0, (double)width - 18.0 - cx) / 40.0, 0.0, 1.0);
                double focus_w   = exp(-d * d * 2.2);
                double sc        = 0.84 + 0.16 * focus_w;
                /* Delayed blur onset: immediate neighbors stay clear, outer choices soften smoothly */
                double blur_mix  = CLAMP((d - 0.68) / 1.15, 0.0, 1.0);
                double fade      = exp(-d * 0.42) * edge_fade * ea_std;
                double tr = 0.88 + (ac.r - 0.88) * focus_w;
                double tg = 0.92 + (ac.g - 0.92) * focus_w;
                double tb = 0.96 + (ac.b - 0.96) * focus_w;
                draw_text_dof(s, cr, opt_choice_label(s, opt->id, i), cx, cy, 0, 12, 600, sc, blur_mix,
                              tr, tg, tb, fade, false, ch_moving || ed_moving || st_moving);
            }
        }
    }
}

/* Custom GPU-accelerated GtkWidget for Settings background:
 *  - Renders ambient glow + dark scrim via pure-C17 rosie_glow_render_bgra(320x80) uploaded
 *    to Vulkan GPU with GSK_SCALING_FILTER_LINEAR (~0.15 ms/frame instead of 40 ms CPU Cairo!)
 *  - Appends Cairo ONLY for the tight floating option/preview band (NOT 1440x440 empty pixels!)
 */
typedef struct {
    GtkWidget    parent_instance;
    SettingsApp *app;
} SettingsGlowCanvas;

typedef struct {
    GtkWidgetClass parent_class;
} SettingsGlowCanvasClass;

G_DEFINE_TYPE(SettingsGlowCanvas, settings_glow_canvas, GTK_TYPE_WIDGET)

static void draw_option_row_pass(
    SettingsApp *s, cairo_t *cr, int cat_idx, double opt_val,
    double opt_cx, double wheel_y, bool above, VoxRgb ac,
    double alpha, double x_shift, double extra_blur, double row_scale, double foc_a,
    bool is_moving, bool record_hit
) {
    if (alpha <= 0.01) return;
    const SettingCat *cat = &kCategories[cat_idx];
    int n_opts = cat_visible_opt_count(s, cat_idx);
    if (record_hit) {
        s->opt_slot_cnt = MIN(n_opts, SET_MAX_OPTS);
        s->opt_slot_y   = wheel_y;
    }
    for (int i = 0; i < n_opts; i++) {
        double rel = (double)i - opt_val;
        double d   = fabs(rel);
        double ox  = opt_cx + rel * SET_OPT_SPACING + x_shift;
        if (record_hit && i < SET_MAX_OPTS) s->opt_slot_cx[i] = ox;
        if (d > 3.2) continue;

        double focus_w  = exp(-d * d * 2.0);
        double sc       = (0.82 + 0.18 * focus_w) * row_scale;
        /* Delayed blur onset: center is razor-sharp, immediate left/right neighbors (~d=1) stay
         * clearly readable with only ~22% soft focus, and outer flanks smoothly blur out!
         */
        double dist_blur = CLAMP((d - 0.72) / 1.25, 0.0, 1.0);
        double blur_mix  = CLAMP(fmax(dist_blur, extra_blur), 0.0, 1.0);
        double fade      = exp(-d * 0.34) * alpha;

        if (focus_w > 0.25 && foc_a > 0.05 && extra_blur < 0.35) {
            paint_soft_aura(s, cr, ox, wheel_y, 68.0, 20.0, ac, alpha * focus_w * foc_a * (1.0 - extra_blur));
        }

        draw_text_dof(s, cr, cat->opts[i].label, ox, wheel_y - (above ? 6.0 : -6.0),
                      0, 14, 600, sc, blur_mix, 0.98, 0.99, 1.0, fade, true, is_moving);

        char vbuf[48];
        opt_format_value(s, &cat->opts[i], vbuf, sizeof(vbuf));
        double vr = 0.82 + (ac.r - 0.82) * focus_w;
        double vg = 0.87 + (ac.g - 0.87) * focus_w;
        double vb = 0.91 + (ac.b - 0.91) * focus_w;
        draw_text_dof(s, cr, vbuf, ox, wheel_y + (above ? 13.0 : -13.0),
                      0, 10, 600, (0.88 + 0.12 * focus_w) * row_scale, blur_mix, vr, vg, vb,
                      fade * (0.72 + 0.24 * focus_w), true, is_moving);
    }
}

static void draw_hub_action_row_pass(
    SettingsApp *s, cairo_t *cr, RosieHubPillar pillar, double act_val,
    double opt_cx, double wheel_y, bool above, VoxRgb ac,
    double alpha, double x_shift, double extra_blur, double row_scale, double foc_a,
    bool is_moving, bool record_hit
) {
    if (alpha <= 0.01) return;
    size_t n_acts = rosie_hub_pillar_action_count_for(&s->hub_nav, pillar);
    if (record_hit) {
        s->hub_act_slot_cnt = (int)MIN(n_acts, (size_t)8);
        s->hub_act_slot_y   = wheel_y;
    }
    const double spacing = 166.0;
    for (size_t i = 0u; i < n_acts; i++) {
        const RosieHubActionMeta *am = rosie_hub_pillar_action_for(&s->hub_nav, pillar, i);
        if (!am) continue;
        double rel = (double)i - act_val;
        double d   = fabs(rel);
        double ox  = opt_cx + rel * spacing + x_shift;
        if (record_hit && i < 8u) s->hub_act_slot_cx[i] = ox;
        if (d > 3.2) continue;

        double focus_w   = exp(-d * d * 2.0);
        double sc        = (0.82 + 0.18 * focus_w) * row_scale;
        double dist_blur = CLAMP((d - 0.72) / 1.25, 0.0, 1.0);
        double blur_mix  = CLAMP(fmax(dist_blur, extra_blur), 0.0, 1.0);
        double fade      = exp(-d * 0.34) * alpha;

        VoxRgb tint = am->destructive ? (VoxRgb){ 0.96, 0.38, 0.44 }
                    : (am->id == ROSIE_HUB_ACT_MEETING_LIVE ? (VoxRgb){ 0.96, 0.42, 0.52 } : ac);
        if (focus_w > 0.25 && foc_a > 0.05 && extra_blur < 0.35) {
            paint_soft_aura(s, cr, ox, wheel_y, 74.0, 20.0, tint,
                            alpha * focus_w * foc_a * (1.0 - extra_blur));
        }

        const char *lbl = am->label;
        if (am->id == ROSIE_HUB_ACT_CHAT_INCOGNITO && s->cfg.privacy_incognito) {
            lbl = "Incognito · On";
        } else if (am->id == ROSIE_HUB_ACT_MEETING_LIVE) {
            lbl = s->hub_status.meeting_paused ? "❚❚ Meeting Paused" : "● Live Meeting";
        }
        double lr = am->destructive ? 0.98 : 0.98;
        double lg = am->destructive ? (0.72 + 0.24 * (1.0 - focus_w)) : 0.99;
        double lb = am->destructive ? (0.74 + 0.22 * (1.0 - focus_w)) : 1.0;
        draw_text_dof(s, cr, lbl, ox, wheel_y - (above ? 4.0 : -4.0),
                      0, 14, 600, sc, blur_mix, lr, lg, lb, fade, true, is_moving);
    }
}

static void draw_settings_floating_layer(SettingsApp *s, cairo_t *cr, int width, int height,
                                         double pill_cx, double pill_cy, double pill_h, double ep) {
    VoxRgb cols[3];
    vox_render_resolve_palette_for_lang(&s->cfg, &s->theme, s->active_lang, cols);
    VoxRgb ac = {
        CLAMP(cols[2].r * 0.72 + 0.28, 0.0, 1.0),
        CLAMP(cols[2].g * 0.72 + 0.28, 0.0, 1.0),
        CLAMP(cols[2].b * 0.72 + 0.28, 0.0, 1.0),
    };

    bool above = settings_places_above(s);
    double dir = above ? -1.0 : 1.0;
    double hs  = CLAMP(s->hub_spring.value, 0.0, 1.0);
    double ed  = CLAMP(s->edit_spring.value, 0.0, 1.0);
    double foc = CLAMP(s->focus_spring.value, 0.0, 1.0); /* 0 = rail focused, 1 = options focused */
    double hub_br = (1.0 - hs) * (1.0 - ed) * ep;
    double br  = hs * (1.0 - ed) * ep;
    double ea  = ed * ep;
    double opt_cx = CLAMP(pill_cx, 280.0, (double)width - 280.0);
    const SettingOpt *opt = current_opt(s);

    /* Live 5s Mic Enrollment floating hint above pill */
    if (s->enroll_active) {
        paint_soft_mist(s, cr, opt_cx, pill_cy + dir * 64.0, 340.0, 52.0, 0.78 * ep);
        const char *hint = s->enroll_saving
            ? "Computing local voiceprint embedding…"
            : "Speak naturally for 5 seconds (Enter to finish early · Esc to cancel)";
        draw_text_smooth(s, cr, hint, opt_cx, pill_cy + dir * 56.0, 0, 12, 500, 1.0,
                         0.94, 0.96, 0.99, 0.92 * ep, true, false);
        return;
    }

    /* 0A. FLOATING OPTICAL-BLUR LIST MODAL: Checked FIRST — never leaks into OID_POSITION or current_opt! */
    if (s->blur_list.open_spring.value > 0.01 && s->list_dock) {
        rosie_blur_list_draw(&s->blur_list, s->list_dock, cr, opt_cx, pill_cy, above, cols, ep);
        if (s->blur_list.active || s->blur_list.open_spring.value > 0.15) {
            return;
        }
    }

    /* Smooth continuous readability mist ONLY when needed (Hub Home, Browse wheel, or non-list visual preview) */
    bool in_settings_edit = (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS && s->editing && !s->blur_list.active);
    bool has_visual_preview = !in_settings_edit ||
        opt->id == OID_EDGE_MARGIN || opt->id == OID_SIDE_MARGIN ||
        opt->id == OID_POSITION || opt->id == OID_CAPTIONS ||
        opt->id == OID_THEME || opt->id == OID_GLOW_INTENSITY ||
        opt->id == OID_PRIMARY_THEME || opt->id == OID_SECONDARY_THEME ||
        opt->id == OID_DEBUG_MASCOT || opt->id == OID_DEBUG_MASCOT_COLOR ||
        opt->id == OID_PAIR_HOST || opt->id == OID_PAIR_REMOTE ||
        opt->id == OID_REMOVE_MODELS || opt->uses_mic_meter;
    if (has_visual_preview && s->blur_list.open_spring.value < 0.05) {
        paint_soft_mist(s, cr, opt_cx, pill_cy + dir * 68.0, 480.0, 82.0, 0.88 * ep);
    }

    bool opt_moving  = fabs(s->opt_spring.velocity) > 0.02 ||
                       fabs((double)s->opt_idx[s->cat_idx] - s->opt_spring.value) > 0.002;
    bool ed_moving   = fabs(s->edit_spring.velocity) > 0.02 ||
                       fabs((s->editing ? 1.0 : 0.0) - s->edit_spring.value) > 0.002;
    bool foc_moving  = fabs(s->focus_spring.velocity) > 0.02 ||
                       fabs(((s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME ? s->hub_focus_rail : s->focus_rail) ? 0.0 : 1.0) - s->focus_spring.value) > 0.002;
    double swap_t    = CLAMP(s->cat_swap_spring.value, 0.0, 1.0);
    bool swap_moving = (swap_t < 0.998);

    /* 1. HUB HOME MODE: Quiet 1-line status whisper + Level-2 action wheel + crisp 1-line description! */
    if (hub_br > 0.01 && s->blur_list.open_spring.value < 0.15) {
        double wheel_y   = pill_cy + dir * (56.0 + 10.0 * foc);
        double row_alpha = (0.50 + 0.50 * foc) * hub_br;
        double row_scale = 0.93 + 0.07 * foc;
        double foc_blur  = 0.40 * (1.0 - foc);
        double hswap_t   = CLAMP(s->hub_swap_spring.value, 0.0, 1.0);
        bool hswap_mov   = (hswap_t < 0.998);
        bool hact_mov    = fabs(s->hub_act_spring.velocity) > 0.02 ||
                           fabs((double)s->hub_nav.selected_action - s->hub_act_spring.value) > 0.002;

        if (hswap_mov && s->hub_prev_pillar >= 0 && s->hub_prev_pillar != (int)s->hub_nav.selected_pillar) {
            double out_a = pow(1.0 - hswap_t, 1.45) * row_alpha;
            double out_x = -(double)s->hub_swap_dir * 42.0 * hswap_t;
            draw_hub_action_row_pass(s, cr, (RosieHubPillar)s->hub_prev_pillar, s->hub_prev_act_val,
                                     opt_cx, wheel_y, above, ac, out_a, out_x,
                                     fmax(foc_blur, CLAMP(hswap_t * 1.15, 0.0, 1.0)),
                                     row_scale, foc, true, false);
        }

        double in_a    = (hswap_mov ? pow(hswap_t, 0.85) : 1.0) * row_alpha;
        double in_x    = hswap_mov ? ((double)s->hub_swap_dir * 42.0 * (1.0 - hswap_t)) : 0.0;
        double in_blur = fmax(foc_blur, hswap_mov ? CLAMP((1.0 - hswap_t) * 1.10, 0.0, 1.0) : 0.0);
        draw_hub_action_row_pass(s, cr, s->hub_nav.selected_pillar, s->hub_act_spring.value,
                                 opt_cx, wheel_y, above, ac, in_a, in_x, in_blur,
                                 row_scale, foc, hact_mov || hswap_mov || foc_moving, true);

        /* Crisp 1-line description beneath/above the active action */
        const RosieHubActionMeta *cur_am = rosie_hub_action_meta(rosie_hub_nav_current_action(&s->hub_nav));
        if (cur_am && cur_am->description) {
            char dyn_desc[128] = "";
            const char *desc_txt = cur_am->description;
            if (cur_am->id == ROSIE_HUB_ACT_MEETING_LIVE && s->hub_status.meeting_active) {
                int64_t total_s = s->hub_status.meeting_elapsed_ms / 1000;
                int64_t hrs = total_s / 3600;
                int64_t mins = (total_s % 3600) / 60;
                int64_t secs = total_s % 60;
                if (hrs > 0) {
                    snprintf(dyn_desc, sizeof(dyn_desc), "%s · %lld:%02lld:%02lld · Open meeting controls",
                             s->hub_status.meeting_paused ? "Paused" : "Recording",
                             (long long)hrs, (long long)mins, (long long)secs);
                } else {
                    snprintf(dyn_desc, sizeof(dyn_desc), "%s · %02lld:%02lld · Open meeting controls",
                             s->hub_status.meeting_paused ? "Paused" : "Recording",
                             (long long)mins, (long long)secs);
                }
                desc_txt = dyn_desc;
            }
            draw_text_smooth(s, cr, desc_txt, opt_cx,
                             pill_cy + dir * (35.0 + 4.0 * foc), 0, 10, 500, 1.0,
                             0.84, 0.88, 0.93, 0.72 * hub_br, true, hswap_mov);
        }

        /* Quiet 1-line live status whisper floating subtly above the action wheel */
        if (s->hub_status.whisper[0]) {
            double wa = (s->hub_status.audit_present && !s->hub_status.audit_ok) ? 0.90 : 0.62;
            double wr = (s->hub_status.audit_present && !s->hub_status.audit_ok) ? 0.98 : 0.82;
            double wg = (s->hub_status.audit_present && !s->hub_status.audit_ok) ? 0.44 : 0.87;
            double wb = (s->hub_status.audit_present && !s->hub_status.audit_ok) ? 0.48 : 0.93;
            draw_text_smooth(s, cr, s->hub_status.whisper, opt_cx,
                             pill_cy + dir * 102.0, 0, 10, 500, 1.0,
                             wr, wg, wb, wa * hub_br, true, false);
        }
    }

    /* 2. SETTINGS BROWSE MODE: Smooth Rail<->Options vertical depth spring + horizontal DoF blur + category glide! */
    if (br > 0.01) {
        /* Pressing Up/Down smoothly lifts/settles, sharpens/softens, and brightens/dims the option row! */
        double wheel_y   = pill_cy + dir * (56.0 + 10.0 * foc + ed * 14.0);
        double row_alpha = (0.48 + 0.52 * foc) * br;
        double row_scale = 0.93 + 0.07 * foc;
        double foc_blur  = 0.42 * (1.0 - foc);

        if (swap_moving && s->prev_cat_idx >= 0 && s->prev_cat_idx != s->cat_idx) {
            double out_a = pow(1.0 - swap_t, 1.45) * row_alpha;
            double out_x = -(double)s->cat_swap_dir * 42.0 * swap_t;
            draw_option_row_pass(s, cr, s->prev_cat_idx, s->prev_opt_val,
                                 opt_cx, wheel_y, above, ac, out_a, out_x,
                                 fmax(foc_blur, CLAMP(swap_t * 1.15, 0.0, 1.0)),
                                 row_scale, foc, true, false);
        }

        double in_a    = (swap_moving ? pow(swap_t, 0.85) : 1.0) * row_alpha;
        double in_x    = swap_moving ? ((double)s->cat_swap_dir * 42.0 * (1.0 - swap_t)) : 0.0;
        double in_blur = fmax(foc_blur, swap_moving ? CLAMP((1.0 - swap_t) * 1.10, 0.0, 1.0) : 0.0);
        draw_option_row_pass(s, cr, s->cat_idx, s->opt_spring.value,
                             opt_cx, wheel_y, above, ac, in_a, in_x, in_blur,
                             row_scale, foc, opt_moving || ed_moving || swap_moving || foc_moving, true);
    }

    /* 3. EDIT MODE: Live visual previews (ONLY on Settings screen when BlurList is NOT active!) */
    if (ea > 0.01 && s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS &&
        !s->blur_list.active && s->blur_list.open_spring.value < 0.05 &&
        !opt_uses_blur_list(opt->id)) {
        double prev_y = pill_cy + dir * (66.0 - (1.0 - ed) * 14.0);

        if (opt->id == OID_EDGE_MARGIN) {
            double edge_y = above ? (double)height : 0.0;
            double p_edge = above ? (pill_cy + pill_h * 0.5) : (pill_cy - pill_h * 0.5);
            cairo_set_source_rgba(cr, ac.r, ac.g, ac.b, 0.88 * ea);
            cairo_set_line_width(cr, 1.8);
            cairo_move_to(cr, pill_cx, p_edge + (above ? 2.0 : -2.0));
            cairo_line_to(cr, pill_cx, edge_y);
            cairo_stroke(cr);
            cairo_move_to(cr, pill_cx - 6.0, p_edge + (above ? 2.0 : -2.0));
            cairo_line_to(cr, pill_cx + 6.0, p_edge + (above ? 2.0 : -2.0));
            cairo_stroke(cr);

            char rtxt[48];
            snprintf(rtxt, sizeof(rtxt), "↕  %d px", s->cfg.edge_margin_px);
            draw_text_smooth(s, cr, rtxt, opt_cx, prev_y, 0, 14, 600, 1.0, 0.98, 0.99, 1.0, ea, true, ed_moving);

        } else if (opt->id == OID_POSITION) {
            draw_position_preview(s, cr, opt_cx, prev_y + dir * 10.0, s->cfg.position, ac, ea);

        } else if (opt->id == OID_CAPTIONS) {
            draw_captions_preview(s, cr, opt_cx, prev_y, ea);

        } else if (opt->id == OID_DEBUG_MASCOT || opt->id == OID_DEBUG_MASCOT_COLOR) {
            if (opt->id == OID_DEBUG_MASCOT && s->cfg.debug_mascot_hud == VOX_MASCOT_HUD_OFF) {
                draw_mini_waveform_preview(s, cr, opt_cx, prev_y, ea);
            } else {
                VoxMascotColorMode cm = s->cfg.debug_mascot_color;
                bool use_acc = (cm != VOX_MASCOT_COLOR_INK);
                VoxRgb theme_acc = cols[0];
                double lum = 0.2126 * theme_acc.r + 0.7152 * theme_acc.g + 0.0722 * theme_acc.b;
                if (lum < 0.36) {
                    double lift = (0.36 - lum) * 0.45;
                    theme_acc.r = CLAMP(theme_acc.r + (1.0 - theme_acc.r) * lift, 0.0, 1.0);
                    theme_acc.g = CLAMP(theme_acc.g + (1.0 - theme_acc.g) * lift, 0.0, 1.0);
                    theme_acc.b = CLAMP(theme_acc.b + (1.0 - theme_acc.b) * lift, 0.0, 1.0);
                }
                const VoxRgb *acc_ptr = (cm == VOX_MASCOT_COLOR_THEME) ? &theme_acc : NULL;
                vox_render_mascot_rose(cr, opt_cx, prev_y + dir * 4.0, 27.0 * ea, &s->debug_mascot_pose, acc_ptr, use_acc);
            }

        } else if (opt->id == OID_THEME || opt->id == OID_GLOW_INTENSITY ||
                   opt->id == OID_PRIMARY_THEME || opt->id == OID_SECONDARY_THEME) {
            double st = (opt->id == OID_THEME) ? CLAMP(s->custom_studio_spring.value, 0.0, 1.0) : 0.0;
            bool show_mascot = (s->cfg.debug_mascot_hud != VOX_MASCOT_HUD_OFF);
            VoxMascotColorMode cm = s->cfg.debug_mascot_color;
            bool use_acc = (cm != VOX_MASCOT_COLOR_INK);
            VoxRgb theme_acc = cols[0];
            double lum = 0.2126 * theme_acc.r + 0.7152 * theme_acc.g + 0.0722 * theme_acc.b;
            if (lum < 0.36) {
                double lift = (0.36 - lum) * 0.45;
                theme_acc.r = CLAMP(theme_acc.r + (1.0 - theme_acc.r) * lift, 0.0, 1.0);
                theme_acc.g = CLAMP(theme_acc.g + (1.0 - theme_acc.g) * lift, 0.0, 1.0);
                theme_acc.b = CLAMP(theme_acc.b + (1.0 - theme_acc.b) * lift, 0.0, 1.0);
            }
            const VoxRgb *acc_ptr = (cm == VOX_MASCOT_COLOR_THEME) ? &theme_acc : NULL;

            if (st > 0.01) {
                /* Custom Theme Studio: 3 glowing Color Orbs + live voice-reactive Mascot OR 22-bar waveform above! */
                double orb_y  = pill_cy + dir * (60.0 + 6.0 * st);
                double wave_y = pill_cy + dir * (118.0 + 4.0 * st);
                paint_soft_mist(s, cr, opt_cx, pill_cy + dir * 88.0, 340.0, 74.0, 0.72 * st * ea);
                draw_custom_color_orbs(s, cr, opt_cx, orb_y, ea * st, s->custom_row == 3);
                if (show_mascot) {
                    vox_render_mascot_rose(cr, opt_cx, wave_y, 26.0 * ea, &s->debug_mascot_pose, acc_ptr, use_acc);
                } else {
                    draw_mini_waveform_preview(s, cr, opt_cx, wave_y, ea);
                }
            } else if (show_mascot) {
                vox_render_mascot_rose(cr, opt_cx, prev_y + dir * 4.0, 27.0 * ea, &s->debug_mascot_pose, acc_ptr, use_acc);
            } else {
                draw_mini_waveform_preview(s, cr, opt_cx, prev_y, ea);
            }

        } else if (opt->id == OID_REMOVE_MODELS) {
            char spec[128];
            bool need_scan = false;
            g_mutex_lock(&s->probe_mu);
            if (s->models_msg[0]) {
                rosie_strlcpy(spec, s->models_msg, sizeof(spec));
            } else if (s->models_valid) {
                snprintf(spec, sizeof(spec), "%.2f GB", (double)s->models_bytes / (1024.0 * 1024.0 * 1024.0));
            } else {
                rosie_strlcpy(spec, "Scanning…", sizeof(spec));
            }
            /* Cache disk stats (refreshed off-thread every 5 s) instead of a 144 Hz filesystem walk. */
            need_scan = !s->models_busy &&
                        (!s->models_valid || (g_get_monotonic_time() - s->models_scan_us) > 5000000LL);
            g_mutex_unlock(&s->probe_mu);
            if (need_scan) settings_start_models_job(s, false);
            draw_text_smooth(s, cr, spec, opt_cx, prev_y, 0, 13, 600, 1.0, 0.94, 0.97, 0.99, ea, true, ed_moving);

        } else if (opt->id == OID_PAIR_HOST) {
            if (!s->pair_qr_valid) settings_refresh_pair_qr(s);
            double card_sz = 144.0;
            double card_cy = pill_cy + dir * (110.0 - (1.0 - ed) * 16.0);
            double card_x0 = opt_cx - card_sz * 0.5;
            double card_y0 = card_cy - card_sz * 0.5;

            paint_soft_mist(s, cr, opt_cx, card_cy, 200.0, 160.0, 0.78 * ea);

            if (s->pair_qr_valid && s->pair_qr.size > 0) {
                draw_rounded_rect(cr, card_x0, card_y0, card_sz, card_sz, 10.0);
                cairo_set_source_rgba(cr, 0.98, 0.99, 1.0, 0.98 * ea);
                cairo_fill(cr);

                double qz   = 9.0;
                double cell = (card_sz - qz * 2.0) / (double)s->pair_qr.size;
                cairo_set_source_rgba(cr, 0.05, 0.06, 0.08, ea);
                for (int qy = 0; qy < s->pair_qr.size; qy++) {
                    for (int qx = 0; qx < s->pair_qr.size; qx++) {
                        if (rosie_qr_get(&s->pair_qr, qx, qy)) {
                            cairo_rectangle(cr, card_x0 + qz + (double)qx * cell,
                                            card_y0 + qz + (double)qy * cell,
                                            cell + 0.15, cell + 0.15);
                        }
                    }
                }
                cairo_fill(cr);
            }

            {
                const char *sec = (s->cfg.server_token && s->cfg.server_token[0]) ? s->cfg.server_token : "none";
                const char *hk  = s->pair_fp[0] ? s->pair_fp : "none";
                int port = s->cfg.server_port > 0 ? s->cfg.server_port : 7878;
                char info_line[220];
                snprintf(info_line, sizeof(info_line),
                         "%s:%d  \xC2\xB7  Secret: %.8s\xE2\x80\xA6  \xC2\xB7  Host Key: %.10s\xE2\x80\xA6",
                         s->pair_ip[0] ? s->pair_ip : "127.0.0.1", port, sec, hk);
                double sub_y = card_cy + dir * (card_sz * 0.5 + 15.0);
                draw_text_smooth(s, cr, info_line, opt_cx, sub_y, 0, 10, 500, 1.0,
                                 0.86, 0.90, 0.95, ea, true, ed_moving);
                if (s->net_action_msg[0]) {
                    draw_text_smooth(s, cr, s->net_action_msg, opt_cx, sub_y + dir * 16.0, 0, 11, 600, 1.0,
                                     ac.r, ac.g, ac.b, ea, true, ed_moving);
                }
            }

        } else if (opt->id == OID_PAIR_REMOTE) {
            char line[160] = "";
            g_mutex_lock(&s->probe_mu);
            if (s->probe_status[0]) rosie_strlcpy(line, s->probe_status, sizeof(line));
            g_mutex_unlock(&s->probe_mu);
            if (line[0]) {
                draw_text_smooth(s, cr, line, opt_cx, prev_y, 0, 12, 600, 1.0,
                                 ac.r, ac.g, ac.b, ea, true, ed_moving);
            }

        } else if (opt->id == OID_SIDE_MARGIN) {
            char rtxt[48];
            snprintf(rtxt, sizeof(rtxt), "%d px", s->cfg.side_margin_px);
            draw_text_smooth(s, cr, rtxt, opt_cx, prev_y, 0, 13, 600, 1.0, 0.98, 0.99, 1.0, ea, true, ed_moving);

        } else if (opt->uses_mic_meter) {
            double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
            bool speech = (live_db >= s->cfg.audio_noise_gate_db);
            char mline[32];
            snprintf(mline, sizeof(mline), "%.0f dB", live_db);
            draw_text_smooth(s, cr, mline, opt_cx, prev_y, 0, 13, 600, 1.0,
                             speech ? ac.r : 0.84, speech ? ac.g : 0.89, speech ? ac.b : 0.93,
                             ea, true, ed_moving);
        }
        /* All other simple choices/sliders stay whisper-clean: ONLY the morphed pill, zero floating clutter! */
    }

    /* 4. Subtle brief action toast whisper (Audit, Bridge Token, Enroll, PQ-PIN, Save feedback) */
    if (s->toast[0] && s->anim_time < s->toast_until + 0.35 && s->blur_list.open_spring.value < 0.10) {
        double rem = (s->toast_until + 0.35) - s->anim_time;
        double ta  = CLAMP(rem / 0.35, 0.0, 1.0) * ep;
        double ty  = pill_cy + dir * ((s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME && !s->editing) ? 124.0 : 104.0);
        draw_text_smooth(s, cr, s->toast, opt_cx, ty, 0, 11, 600, 1.0,
                         ac.r, ac.g, ac.b, ta * 0.94, true, false);
    }
}

static void settings_glow_canvas_snapshot(GtkWidget *widget, GtkSnapshot *snap) {
    SettingsGlowCanvas *self = (SettingsGlowCanvas *)widget;
    SettingsApp *s = self->app;
    if (!s || !s->glow_rgba) return;

    int w = gtk_widget_get_width(widget);
    int h = gtk_widget_get_height(widget);
    if (w <= 4 || h <= 4) return;
    double ep = CLAMP(s->enter_spring.value, 0.0, 1.0);
    if (ep <= 0.005) return;

    graphene_rect_t pb;
    double pill_cx = (double)w * 0.5;
    double pill_cy = settings_places_above(s) ? ((double)h - (double)s->cfg.edge_margin_px - 23.0)
                                              : ((double)s->cfg.edge_margin_px + 23.0);
    double pill_w  = s->pill_w_spring.value;
    double pill_h  = (double)SET_PILL_H;
    if (gtk_widget_compute_bounds(s->rail_pill, widget, &pb)) {
        pill_cx = pb.origin.x + pb.size.width  * 0.5;
        pill_cy = pb.origin.y + pb.size.height * 0.5;
        pill_w  = pb.size.width;
        pill_h  = pb.size.height;
    }

    /* 1. GPU-accelerated 320x80 ambient glow + dark scrim -> Vulkan bilinear upscale @ 144 Hz! */
    VoxRgb pal[3];
    vox_render_resolve_palette_for_lang(&s->cfg, &s->theme, s->active_lang, pal);
    RosieGlowParams gp = {
        .surf_w         = (double)w,
        .surf_h         = (double)h,
        .pill_w         = pill_w,
        .pill_h         = pill_h,
        .pill_cx        = pill_cx,
        .pill_cy        = pill_cy,
        .position       = s->cfg.position,
        .mode           = ROSIE_GLOW_RECORDING,
        .palette        = { { pal[0].r, pal[0].g, pal[0].b },
                            { pal[1].r, pal[1].g, pal[1].b },
                            { pal[2].r, pal[2].g, pal[2].b } },
        .glow_intensity = s->cfg.glow_intensity,
        .enter_progress = ep,
        .voice_level    = s->mic_stream ? CLAMP(0.22 + 0.78 * s->meter_spring.value, 0.22, 1.0) : 0.22,
        .anim_time      = s->anim_time,
        .edit_mode      = false,
    };
    rosie_glow_render_bgra(s->glow_rgba, SET_GLOW_TEX_W, SET_GLOW_TEX_H, &gp);

    GBytes *bytes = g_bytes_new_static(s->glow_rgba, (size_t)SET_GLOW_TEX_W * (size_t)SET_GLOW_TEX_H * 4U);
    GdkTexture *tex = gdk_memory_texture_new(
        SET_GLOW_TEX_W, SET_GLOW_TEX_H,
        GDK_MEMORY_B8G8R8A8_PREMULTIPLIED,
        bytes,
        (size_t)SET_GLOW_TEX_W * 4U
    );
    g_bytes_unref(bytes);
    graphene_rect_t full = GRAPHENE_RECT_INIT(0.0f, 0.0f, (float)w, (float)h);
    gtk_snapshot_append_scaled_texture(snap, tex, GSK_SCALING_FILTER_LINEAR, &full);
    g_object_unref(tex);

    /* 2. Tight Cairo surface ONLY for the floating band (full window height when BlurList is open -> ZERO clipping!). */
    bool above = settings_places_above(s);
    bool list_open = (s->blur_list.open_spring.value > 0.01);
    float band_y0 = list_open ? 0.0f : (above ? fmaxf(0.0f, (float)(pill_cy - 236.0)) : 0.0f);
    float band_y1 = list_open ? (float)h : (above ? (float)h : fminf((float)h, (float)(pill_cy + 236.0)));
    graphene_rect_t band = GRAPHENE_RECT_INIT(0.0f, band_y0, (float)w, fmaxf(4.0f, band_y1 - band_y0));
    cairo_t *cr = gtk_snapshot_append_cairo(snap, &band);
    draw_settings_floating_layer(s, cr, w, h, pill_cx, pill_cy, pill_h, ep);
    cairo_destroy(cr);
}

static void settings_glow_canvas_class_init(SettingsGlowCanvasClass *klass) {
    GTK_WIDGET_CLASS(klass)->snapshot = settings_glow_canvas_snapshot;
}

static void settings_glow_canvas_init(SettingsGlowCanvas *self) {
    self->app = NULL;
    gtk_widget_set_can_target(GTK_WIDGET(self), FALSE);
}

static GtkWidget *settings_glow_canvas_new(SettingsApp *app) {
    SettingsGlowCanvas *c = (SettingsGlowCanvas *)g_object_new(settings_glow_canvas_get_type(), NULL);
    c->app = app;
    return GTK_WIDGET(c);
}

static void settings_apply_edge_margin(SettingsApp *s, int m) {
    if (m == s->last_edge_margin) return;
    s->last_edge_margin = m;
    VoxPosition pos = s->cfg.position;
    if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
        gtk_widget_set_margin_bottom(s->wrapper, m);
    } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        gtk_widget_set_margin_top(s->wrapper, m);
    }
}

static void settings_apply_position(SettingsApp *s) {
    GtkWindow *win = GTK_WINDOW(s->win);
    VoxPosition pos = s->cfg.position;
    int em = s->cfg.edge_margin_px;
    int sm = s->cfg.side_margin_px;

    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  FALSE);

    gtk_widget_set_margin_top(s->wrapper, 0);
    gtk_widget_set_margin_bottom(s->wrapper, 0);
    gtk_widget_set_margin_start(s->wrapper, 0);
    gtk_widget_set_margin_end(s->wrapper, 0);

    if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        if (pos == VOX_POS_BOTTOM_LEFT)  gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  TRUE);
        if (pos == VOX_POS_BOTTOM_RIGHT) gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_widget_set_size_request(s->overlay, SET_SURF_W, SET_SURF_H);
        gtk_widget_set_size_request(s->bg_area, SET_SURF_W, SET_SURF_H);
        gtk_window_set_default_size(win, SET_SURF_W, SET_SURF_H);
        gtk_widget_set_valign(s->wrapper, GTK_ALIGN_END);
        gtk_widget_set_margin_bottom(s->wrapper, em);
        if (pos == VOX_POS_BOTTOM_LEFT) {
            gtk_widget_set_halign(s->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(s->wrapper, sm);
        } else if (pos == VOX_POS_BOTTOM_RIGHT) {
            gtk_widget_set_halign(s->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(s->wrapper, sm);
        } else {
            gtk_widget_set_halign(s->wrapper, GTK_ALIGN_CENTER);
        }
    } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        if (pos == VOX_POS_TOP_LEFT)  gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  TRUE);
        if (pos == VOX_POS_TOP_RIGHT) gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_widget_set_size_request(s->overlay, SET_SURF_W, SET_SURF_H);
        gtk_widget_set_size_request(s->bg_area, SET_SURF_W, SET_SURF_H);
        gtk_window_set_default_size(win, SET_SURF_W, SET_SURF_H);
        gtk_widget_set_valign(s->wrapper, GTK_ALIGN_START);
        gtk_widget_set_margin_top(s->wrapper, em);
        if (pos == VOX_POS_TOP_LEFT) {
            gtk_widget_set_halign(s->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(s->wrapper, sm);
        } else if (pos == VOX_POS_TOP_RIGHT) {
            gtk_widget_set_halign(s->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(s->wrapper, sm);
        } else {
            gtk_widget_set_halign(s->wrapper, GTK_ALIGN_CENTER);
        }
    } else {
        gtk_widget_set_size_request(s->overlay, SET_CENTER_W, SET_CENTER_H);
        gtk_widget_set_size_request(s->bg_area, SET_CENTER_W, SET_CENTER_H);
        gtk_window_set_default_size(win, SET_CENTER_W, SET_CENTER_H);
        gtk_widget_set_halign(s->wrapper, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(s->wrapper, GTK_ALIGN_END);
        gtk_widget_set_margin_bottom(s->wrapper, 96);
    }
    s->last_edge_margin = -1;
}

static void settings_finish_close(SettingsApp *s);

static gboolean on_settings_tick(GtkWidget *w, GdkFrameClock *clk, gpointer ud) {
    (void)w;
    SettingsApp *s = (SettingsApp *)ud;
    gint64 now = gdk_frame_clock_get_frame_time(clk);
    double dt = (s->last_frame_us > 0) ? CLAMP((double)(now - s->last_frame_us) / 1e6, 0.001, 0.05) : 0.016;
    s->last_frame_us = now;
    s->anim_time += dt;

    const SettingOpt *opt = current_opt(s);
    double target_pw = (s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME)
        ? SET_PILL_HUB_W
        : scope_browse_pill_w(s->scope);
    if (s->enroll_active || s->rename_active) {
        target_pw = SET_PILL_ENROLL_W;
    } else if (s->blur_list.active) {
        target_pw = SET_PILL_CHOICE_W;
    } else if (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS && s->editing) {
        if (s->custom_studio)             target_pw = SET_PILL_STUDIO_W;
        else if (opt->id == OID_CAPTIONS) target_pw = SET_PILL_STUDIO_W;
        else if (opt->id == OID_POSITION) target_pw = 248.0;
        else if (opt->kind == OPT_SLIDER) target_pw = SET_PILL_SLIDER_W;
        else                              target_pw = SET_PILL_CHOICE_W;
    }

    if (s->custom_dirty && s->anim_time >= s->custom_save_at) {
        custom_theme_flush_save(s);
    }
    if (s->cap_dirty && s->anim_time >= s->cap_save_at) {
        cap_tuner_flush_save(s);
    }

    /* Live 5s Mic Voice Enrollment state transitions (off-UI-thread encode + tracked join!) */
    if (s->enroll_active) {
        if (!s->enroll_saving) {
            size_t captured = 0u;
            g_mutex_lock(&s->enroll_mu);
            captured = s->enroll_pcm_len;
            g_mutex_unlock(&s->enroll_mu);
            if (captured >= SET_ENROLL_TARGET_SAMPLES) {
                settings_enroll_begin_encode(s);
            }
        } else {
            bool done = false;
            bool ok   = false;
            char emsg[128] = "";
            g_mutex_lock(&s->enroll_mu);
            done = s->enroll_done_pending;
            if (done) {
                s->enroll_done_pending = false;
                ok = s->enroll_result_ok;
                rosie_strlcpy(emsg, s->enroll_msg, sizeof(emsg));
            }
            g_mutex_unlock(&s->enroll_mu);
            if (done) {
                if (s->enroll_thread) {
                    GThread *th = s->enroll_thread;
                    s->enroll_thread = NULL;
                    g_thread_join(th);
                }
                s->enroll_active = false;
                s->enroll_saving = false;
                settings_reload_speakers(s);
                settings_refresh_hub_status(s, false);
                if (s->cfg.audio_sound_effects) {
                    settings_play_sfx_throttled(s, ok ? ROSIE_SFX_SENT : ROSIE_SFX_HIDE,
                                                s->cfg.audio_sound_volume);
                }
                settings_show_toast(s, emsg[0] ? emsg : (ok ? "Voice enrolled" : "Enrollment failed"), 2.4);
            }
        }
    }

    /* Live Smart Home Auto-Discovery completion poll */
    if (s->iot_disc_busy) {
        bool d_done = false;
        char d_msg[128] = "";
        RosieIotConfig d_cfg;
        rosie_iot_config_init(&d_cfg);
        g_mutex_lock(&s->iot_disc_mu);
        d_done = s->iot_disc_done_pending;
        if (d_done) {
            s->iot_disc_done_pending = false;
            d_cfg = s->iot_disc_out_cfg;
            memset(&s->iot_disc_out_cfg, 0, sizeof(s->iot_disc_out_cfg));
            rosie_strlcpy(d_msg, s->iot_disc_msg, sizeof(d_msg));
        }
        g_mutex_unlock(&s->iot_disc_mu);
        if (d_done) {
            if (s->iot_disc_thread) {
                GThread *th = s->iot_disc_thread;
                s->iot_disc_thread = NULL;
                g_thread_join(th);
            }
            s->iot_disc_busy = false;
            rosie_iot_config_clear(&s->iot_cfg);
            s->iot_cfg = d_cfg;
            if (s->iot_dev_sel >= (int)s->iot_cfg.device_count) s->iot_dev_sel = 0;
            settings_refresh_hub_status(s, false);
            settings_show_toast(s, d_msg[0] ? d_msg : "Discovery complete", 2.6);
            if (s->cfg.audio_sound_effects) {
                settings_play_sfx_throttled(s, ROSIE_SFX_SENT, s->cfg.audio_sound_volume);
            }
        }
    }

    bool animating = s->closing || s->needs_redraw || s->custom_dirty || s->cap_dirty ||
                     s->enroll_active || s->rename_active || s->iot_disc_busy;
    s->needs_redraw = false;

    double target_hub = (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS) ? 1.0 : 0.0;
    vox_spring_step(&s->hub_spring, target_hub, dt);
    if (fabs(target_hub - s->hub_spring.value) < 0.002 && fabs(s->hub_spring.velocity) < 0.02) {
        vox_spring_reset(&s->hub_spring, target_hub);
    } else {
        animating = true;
    }
    for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
        double tg = ((int)s->hub_nav.selected_pillar == i) ? 1.0 : 0.0;
        vox_spring_step(&s->hub_pillar_glow[i], tg, dt);
        if (fabs(tg - s->hub_pillar_glow[i].value) < 0.001 && fabs(s->hub_pillar_glow[i].velocity) < 0.01) {
            vox_spring_reset(&s->hub_pillar_glow[i], tg);
        } else {
            animating = true;
        }
    }
    double target_hlens = (double)s->hub_nav.selected_pillar;
    vox_spring_step(&s->hub_pillar_lens, target_hlens, dt);
    if (fabs(target_hlens - s->hub_pillar_lens.value) < 0.001 && fabs(s->hub_pillar_lens.velocity) < 0.008) {
        vox_spring_reset(&s->hub_pillar_lens, target_hlens);
    } else {
        animating = true;
    }
    vox_spring_step(&s->hub_act_spring, (double)s->hub_nav.selected_action, dt);
    if (fabs((double)s->hub_nav.selected_action - s->hub_act_spring.value) < 0.002 &&
        fabs(s->hub_act_spring.velocity) < 0.02) {
        vox_spring_reset(&s->hub_act_spring, (double)s->hub_nav.selected_action);
    } else {
        animating = true;
    }
    vox_spring_step(&s->hub_swap_spring, 1.0, dt);
    if (fabs(1.0 - s->hub_swap_spring.value) < 0.003 && fabs(s->hub_swap_spring.velocity) < 0.02) {
        vox_spring_reset(&s->hub_swap_spring, 1.0);
        s->hub_prev_pillar = (int)s->hub_nav.selected_pillar;
    } else {
        animating = true;
    }

    double target_ep = s->closing ? 0.0 : 1.0;
    vox_spring_step(&s->enter_spring, target_ep, dt);
    if (fabs(target_ep - s->enter_spring.value) < 0.002 && fabs(s->enter_spring.velocity) < 0.02) {
        vox_spring_reset(&s->enter_spring, target_ep);
    } else {
        animating = true;
    }

    if (s->closing && s->enter_spring.value <= 0.008) {
        settings_finish_close(s);
        return G_SOURCE_REMOVE;
    }

    for (int i = 0; i < SET_CAT_COUNT; i++) {
        double tg = (i == s->cat_idx) ? 1.0 : 0.0;
        vox_spring_step(&s->cat_glow[i], tg, dt);
        if (fabs(tg - s->cat_glow[i].value) < 0.001 && fabs(s->cat_glow[i].velocity) < 0.01) {
            vox_spring_reset(&s->cat_glow[i], tg);
        } else {
            animating = true;
        }
    }
    double target_lens = (double)(s->cat_idx - scope_cat_start(s->scope));
    vox_spring_step(&s->cat_lens, target_lens, dt);
    if (fabs(target_lens - s->cat_lens.value) < 0.001 && fabs(s->cat_lens.velocity) < 0.008) {
        vox_spring_reset(&s->cat_lens, target_lens);
    } else {
        animating = true;
    }
    vox_spring_step(&s->pill_kick, 0.0, dt);
    if (fabs(s->pill_kick.value) < 0.12 && fabs(s->pill_kick.velocity) < 1.0) {
        vox_spring_reset(&s->pill_kick, 0.0);
    } else {
        animating = true;
    }
    vox_spring_step(&s->cat_swap_spring, 1.0, dt);
    if (fabs(1.0 - s->cat_swap_spring.value) < 0.003 && fabs(s->cat_swap_spring.velocity) < 0.02) {
        vox_spring_reset(&s->cat_swap_spring, 1.0);
        s->prev_cat_idx = s->cat_idx;
    } else {
        animating = true;
    }
    bool rail_foc = (s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME) ? s->hub_focus_rail : s->focus_rail;
    double target_foc = rail_foc ? 0.0 : 1.0;
    vox_spring_step(&s->focus_spring, target_foc, dt);
    if (fabs(target_foc - s->focus_spring.value) < 0.002 && fabs(s->focus_spring.velocity) < 0.02) {
        vox_spring_reset(&s->focus_spring, target_foc);
    } else {
        animating = true;
    }
    vox_spring_step(&s->opt_spring, (double)s->opt_idx[s->cat_idx], dt);
    if (fabs((double)s->opt_idx[s->cat_idx] - s->opt_spring.value) < 0.002 && fabs(s->opt_spring.velocity) < 0.02) {
        vox_spring_reset(&s->opt_spring, (double)s->opt_idx[s->cat_idx]);
    } else {
        animating = true;
    }
    double target_ed = (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS && s->editing && !s->blur_list.active) ? 1.0 : 0.0;
    vox_spring_step(&s->edit_spring, target_ed, dt);
    if (fabs(target_ed - s->edit_spring.value) < 0.002 && fabs(s->edit_spring.velocity) < 0.02) {
        vox_spring_reset(&s->edit_spring, target_ed);
    } else {
        animating = true;
    }
    double target_st = (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS && s->editing && !s->blur_list.active && s->custom_studio) ? 1.0 : 0.0;
    vox_spring_step(&s->custom_studio_spring, target_st, dt);
    if (fabs(target_st - s->custom_studio_spring.value) < 0.002 && fabs(s->custom_studio_spring.velocity) < 0.02) {
        vox_spring_reset(&s->custom_studio_spring, target_st);
    } else {
        animating = true;
    }
    vox_spring_step(&s->custom_stop_lens, (double)s->custom_stop, dt);
    if (fabs((double)s->custom_stop - s->custom_stop_lens.value) < 0.001 && fabs(s->custom_stop_lens.velocity) < 0.008) {
        vox_spring_reset(&s->custom_stop_lens, (double)s->custom_stop);
    } else {
        animating = true;
    }
    vox_spring_step(&s->pill_w_spring, target_pw, dt);
    if (fabs(target_pw - s->pill_w_spring.value) < 0.6 && fabs(s->pill_w_spring.velocity) < 4.0) {
        vox_spring_reset(&s->pill_w_spring, target_pw);
    } else {
        animating = true;
    }
    double target_ch = opt_get_value(s, opt->id);
    vox_spring_step(&s->choice_spring, target_ch, dt);
    if (fabs(target_ch - s->choice_spring.value) < 0.002 && fabs(s->choice_spring.velocity) < 0.02) {
        vox_spring_reset(&s->choice_spring, target_ch);
    } else {
        animating = true;
    }
    if (rosie_blur_list_tick(&s->blur_list, dt)) {
        animating = true;
    }

    if (s->mic_stream) {
        animating = true;
        double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
        double norm = CLAMP((live_db - s->cfg.audio_noise_gate_db) /
                            fmax(10.0, s->cfg.audio_ceiling_db - s->cfg.audio_noise_gate_db), 0.0, 1.0);
        vox_spring_step(&s->meter_spring, norm, dt);

        /* Scroll 22 live voice waveform bars smoothly (~30 Hz) for real-time Theme/Studio voice preview! */
        s->voice_bar_accum += dt;
        if (s->voice_bar_accum >= 0.032) {
            s->voice_bar_accum = 0.0;
            memmove(&s->voice_bars[0], &s->voice_bars[1], (SET_VOICE_BARS - 1) * sizeof(double));
            s->voice_bars[SET_VOICE_BARS - 1] = CLAMP(s->meter_spring.value, 0.0, 1.0);
        }
    } else {
        vox_spring_step(&s->meter_spring, 0.0, dt);
        if (fabs(s->meter_spring.value) < 0.002 && fabs(s->meter_spring.velocity) < 0.02) {
            vox_spring_reset(&s->meter_spring, 0.0);
        } else {
            animating = true;
        }
    }

    bool want_mascot_tick = (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS && s->editing && !s->blur_list.active) && (
        opt->id == OID_DEBUG_MASCOT_COLOR ||
        (opt->id == OID_DEBUG_MASCOT && s->cfg.debug_mascot_hud != VOX_MASCOT_HUD_OFF) ||
        (s->cfg.debug_mascot_hud != VOX_MASCOT_HUD_OFF &&
         (opt->id == OID_THEME || opt->id == OID_GLOW_INTENSITY ||
          opt->id == OID_PRIMARY_THEME || opt->id == OID_SECONDARY_THEME))
    );
    if (want_mascot_tick) {
        animating = true;
        RosieMascotInput minp;
        memset(&minp, 0, sizeof(minp));
        minp.state = ROSIE_MASCOT_LISTENING;
        minp.personality = (s->cfg.debug_mascot_hud == VOX_MASCOT_HUD_CALM)
            ? ROSIE_PERSONALITY_CALM : ROSIE_PERSONALITY_PLAYFUL;
        g_mutex_lock(&s->mascot_mu);
        bool fresh = (s->mascot_af_us > 0 && (g_get_monotonic_time() - s->mascot_af_us) < 140000);
        RosieMascotAudioFrame af = s->mascot_af;
        g_mutex_unlock(&s->mascot_mu);
        if (fresh) {
            double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
            double gm = (live_db >= s->cfg.audio_noise_gate_db) ? 1.0 : 0.0;
            minp.voice_level      = af.voice_level      * gm;
            minp.voice_peak       = af.voice_peak       * gm;
            minp.voice_brightness = af.voice_brightness * gm;
            for (int b = 0; b < ROSIE_ROSE_PETALS; b++) minp.band_energy[b] = af.band_energy[b] * gm;
        }
        rosie_mascot_step(&s->debug_mascot, &minp, dt, &s->debug_mascot_pose);
    }

    if (s->toast[0] && s->anim_time <= s->toast_until + 0.35) {
        animating = true;
    }
    g_mutex_lock(&s->probe_mu);
    if (s->probe_dirty) {
        s->probe_dirty = false;
        animating = true;
    }
    g_mutex_unlock(&s->probe_mu);

    int req_w = (((int)lrint(s->pill_w_spring.value + s->pill_kick.value)) / 2) * 2;
    if (req_w < 220) req_w = 220;
    if (req_w != s->last_pill_req_w) {
        s->last_pill_req_w = req_w;
        gtk_widget_set_size_request(s->rail_pill, req_w, SET_PILL_H);
        animating = true;
    }

    double ep = CLAMP(s->enter_spring.value, 0.0, 1.0);
    if (animating) {
        gtk_widget_set_opacity(s->rail_pill, ep);

        int em = (int)lrint((double)s->cfg.edge_margin_px - 20.0 * (1.0 - ep));
        settings_apply_edge_margin(s, MAX(4, em));

        gtk_widget_queue_draw(s->bg_area);
        gtk_widget_queue_draw(s->rail_area);
    }
    return G_SOURCE_CONTINUE;
}

static void settings_finish_close(SettingsApp *s) {
    settings_cancel_tts_preview(s);
    settings_enroll_cancel(s, true);
    custom_theme_flush_save(s);
    cap_tuner_flush_save(s);
    s->custom_studio = false;
    s->editing = false;
    sync_mic_meter(s);
    if (s->tick_id && s->win) {
        gtk_widget_remove_tick_callback(s->win, s->tick_id);
        s->tick_id = 0;
    }
    if (s->win) {
        gtk_layer_set_keyboard_mode(GTK_WINDOW(s->win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        gtk_widget_set_visible(s->win, FALSE);
        gtk_window_destroy(GTK_WINDOW(s->win));
        s->win = NULL;
        GdkDisplay *disp = gdk_display_get_default();
        if (disp) gdk_display_sync(disp);
    }
    g_application_quit(G_APPLICATION(s->app));
}

static void settings_close(SettingsApp *s) {
    if (s->closing) return;
    settings_cancel_tts_preview(s);
    settings_enroll_cancel(s, true);
    if (s->cfg.audio_sound_effects) {
        rosie_synth_play(ROSIE_SFX_HIDE, s->cfg.audio_sound_volume);
    }
    custom_theme_flush_save(s);
    cap_tuner_flush_save(s);
    s->closing = true;
    s->custom_studio = false;
    s->editing = false;
    sync_mic_meter(s);
    if (s->win) {
        /* Release keyboard grab immediately while the closing animation glides smoothly out! */
        gtk_layer_set_keyboard_mode(GTK_WINDOW(s->win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    }
}

/* Spatial 2D position movement with hard edges (ZERO wrapping / ZERO looping!):
 *   dx = -1 (Left) / +1 (Right), dy = -1 (Up) / +1 (Down)
 */
static void settings_move_position_2d(SettingsApp *s, int dx, int dy) {
    if (!s || s->hub_nav.screen != ROSIE_HUB_SCREEN_SETTINGS ||
        !s->editing || s->blur_list.active || current_opt(s)->id != OID_POSITION) {
        return;
    }
    VoxPosition cur = s->cfg.position;
    VoxPosition nxt = cur;

    if (dx < 0) {
        if      (cur == VOX_POS_BOTTOM_RIGHT)  nxt = VOX_POS_BOTTOM_CENTER;
        else if (cur == VOX_POS_BOTTOM_CENTER) nxt = VOX_POS_BOTTOM_LEFT;
        else if (cur == VOX_POS_TOP_RIGHT)     nxt = VOX_POS_TOP_CENTER;
        else if (cur == VOX_POS_TOP_CENTER)    nxt = VOX_POS_TOP_LEFT;
    } else if (dx > 0) {
        if      (cur == VOX_POS_BOTTOM_LEFT)   nxt = VOX_POS_BOTTOM_CENTER;
        else if (cur == VOX_POS_BOTTOM_CENTER) nxt = VOX_POS_BOTTOM_RIGHT;
        else if (cur == VOX_POS_TOP_LEFT)      nxt = VOX_POS_TOP_CENTER;
        else if (cur == VOX_POS_TOP_CENTER)    nxt = VOX_POS_TOP_RIGHT;
    } else if (dy < 0) {
        if      (cur == VOX_POS_BOTTOM_LEFT)   nxt = VOX_POS_TOP_LEFT;
        else if (cur == VOX_POS_BOTTOM_RIGHT)  nxt = VOX_POS_TOP_RIGHT;
        else if (cur == VOX_POS_BOTTOM_CENTER) nxt = VOX_POS_CENTER;
        else if (cur == VOX_POS_CENTER)        nxt = VOX_POS_TOP_CENTER;
    } else if (dy > 0) {
        if      (cur == VOX_POS_TOP_LEFT)      nxt = VOX_POS_BOTTOM_LEFT;
        else if (cur == VOX_POS_TOP_RIGHT)     nxt = VOX_POS_BOTTOM_RIGHT;
        else if (cur == VOX_POS_TOP_CENTER)    nxt = VOX_POS_CENTER;
        else if (cur == VOX_POS_CENTER)        nxt = VOX_POS_BOTTOM_CENTER;
    }

    if (nxt != cur) {
        settings_save_and_apply(s, current_opt(s), (double)nxt);
    }
}

static void settings_switch_category(SettingsApp *s, int next_idx, int dir) {
    if (next_idx < 0 || next_idx >= SET_CAT_COUNT || next_idx == s->cat_idx) return;
    s->spk_remove_armed = false;
    s->prev_cat_idx = s->cat_idx;
    s->prev_opt_val = s->opt_spring.value;
    s->cat_swap_dir = (dir >= 0) ? +1 : -1;
    s->cat_idx      = next_idx;
    s->scope        = (next_idx >= SET_ROSIE_CATS) ? 1 : 0;
    s->scope_cat[s->scope] = next_idx;
    s->pill_kick.velocity += 110.0; /* gentle fluid macOS Dock width breath on category glide */
    vox_spring_reset(&s->opt_spring, (double)s->opt_idx[s->cat_idx]);
    vox_spring_reset(&s->cat_swap_spring, 0.0);
}

static void settings_switch_scope(SettingsApp *s) {
    if (!s) return;
    custom_theme_flush_save(s);
    cap_tuner_flush_save(s);
    s->custom_studio = false;
    s->editing       = false;
    s->focus_rail    = false;

    int next_scope = 1 - s->scope;
    int next_cat   = s->scope_cat[next_scope];
    int sc_start   = scope_cat_start(next_scope);
    int sc_count   = scope_cat_count(next_scope);
    if (next_cat < sc_start || next_cat >= sc_start + sc_count) next_cat = sc_start;

    int dir = (next_scope > s->scope) ? +1 : -1;
    s->prev_cat_idx = s->cat_idx;
    s->prev_opt_val = s->opt_spring.value;
    s->cat_swap_dir = dir;
    s->scope        = next_scope;
    s->cat_idx      = next_cat;
    s->scope_cat[next_scope] = next_cat;

    vox_spring_reset(&s->cat_lens, (double)(next_cat - sc_start));
    vox_spring_reset(&s->opt_spring, (double)s->opt_idx[next_cat]);
    vox_spring_reset(&s->cat_swap_spring, 0.0);
    s->pill_kick.velocity += 125.0;
    if (s->cfg.audio_sound_effects) {
        settings_play_sfx_throttled(s, ROSIE_SFX_START, s->cfg.audio_sound_volume * 0.75);
    }
    sync_mic_meter(s);
}

static void custom_studio_step_channel(SettingsApp *s, int dir, bool fine) {
    int si = CLAMP(s->custom_stop, 0, 2);
    if (s->custom_row == 3) {
        s->custom_stop = (si + dir + 3) % 3;
        return;
    }
    if (s->custom_row == 0) {
        double step = fine ? 1.5 : 6.0;
        s->custom_h[si] = fmod(s->custom_h[si] + (double)dir * step + 360.0, 360.0);
    } else if (s->custom_row == 1) {
        double step = fine ? 0.01 : 0.04;
        s->custom_s[si] = CLAMP(s->custom_s[si] + (double)dir * step, 0.0, 1.0);
    } else {
        double step = fine ? 0.01 : 0.03;
        s->custom_l[si] = CLAMP(s->custom_l[si] + (double)dir * step, 0.20, 0.85);
    }
    custom_theme_sync_cfg(s);
    s->custom_dirty   = true;
    s->custom_save_at = s->anim_time + 0.18;
}

static void settings_hub_switch_pillar(SettingsApp *s, RosieHubPillar next, int dir) {
    if (!s || next == s->hub_nav.selected_pillar) return;
    s->hub_prev_pillar  = (int)s->hub_nav.selected_pillar;
    s->hub_prev_act_val = s->hub_act_spring.value;
    s->hub_swap_dir     = (dir >= 0) ? +1 : -1;
    rosie_hub_nav_select_pillar(&s->hub_nav, next);
    s->pill_kick.velocity += 105.0;
    vox_spring_reset(&s->hub_act_spring, (double)s->hub_nav.selected_action);
    vox_spring_reset(&s->hub_swap_spring, 0.0);
    s->needs_redraw = true;
}

static void settings_enter_settings_cat(SettingsApp *s, int target_cat, bool keep_return_pillar) {
    if (!s) return;
    bool system_engine = (target_cat >= SET_ROSIE_CATS);
    RosieHubPillar prev_pillar = s->hub_nav.selected_pillar;
    rosie_hub_nav_enter_settings_tab(&s->hub_nav, system_engine);
    if (keep_return_pillar) {
        s->hub_nav.selected_pillar = prev_pillar;
    }
    int next_scope = system_engine ? 1 : 0;
    int sc_start   = scope_cat_start(next_scope);
    int sc_count   = scope_cat_count(next_scope);
    int next_cat   = target_cat;
    if (next_cat < sc_start || next_cat >= sc_start + sc_count) next_cat = sc_start;
    s->scope             = next_scope;
    s->cat_idx           = next_cat;
    s->scope_cat[next_scope] = next_cat;
    s->prev_cat_idx      = next_cat;
    s->focus_rail        = false;
    s->editing           = false;
    s->spk_remove_armed  = false;
    rosie_blur_list_close(&s->blur_list);
    vox_spring_reset(&s->cat_lens, (double)(next_cat - sc_start));
    vox_spring_reset(&s->opt_spring, (double)s->opt_idx[next_cat]);
    vox_spring_reset(&s->cat_swap_spring, 1.0);
    s->pill_kick.velocity += 120.0;
    if (s->cfg.audio_sound_effects) {
        settings_play_sfx_throttled(s, ROSIE_SFX_START, s->cfg.audio_sound_volume * 0.8);
    }
    s->needs_redraw = true;
}

static void settings_enter_settings_from_hub(SettingsApp *s, bool system_engine) {
    if (!s) return;
    int next_scope = system_engine ? 1 : 0;
    int sc_start   = scope_cat_start(next_scope);
    int sc_count   = scope_cat_count(next_scope);
    int next_cat   = s->scope_cat[next_scope];
    if (next_cat < sc_start || next_cat >= sc_start + sc_count) next_cat = sc_start;
    settings_enter_settings_cat(s, next_cat, false);
}

static void settings_hub_exec_action(SettingsApp *s, RosieHubActionId act) {
    if (!s) return;
    switch (act) {
        case ROSIE_HUB_ACT_CHAT_START:
            settings_send_agent_ipc(s, "chat-start");
            settings_close(s);
            break;
        case ROSIE_HUB_ACT_CHAT_SCREEN:
            settings_send_agent_ipc(s, "look-screen");
            settings_close(s);
            break;
        case ROSIE_HUB_ACT_CHAT_INCOGNITO:
            s->cfg.privacy_incognito = !s->cfg.privacy_incognito;
            rosie_config_write_key(s->config_path, "privacy", "incognito",
                                   s->cfg.privacy_incognito ? "true" : "false");
            settings_send_agent_ipc(s, s->cfg.privacy_incognito ? "incognito-on" : "incognito-off");
            settings_refresh_hub_status(s, false);
            if (s->cfg.audio_sound_effects) {
                settings_play_sfx_throttled(s, s->cfg.privacy_incognito ? ROSIE_SFX_HIDE : ROSIE_SFX_START,
                                            s->cfg.audio_sound_volume);
            }
            settings_show_toast(s, s->cfg.privacy_incognito ? "Incognito · On" : "Incognito · Off", 1.6);
            break;

        case ROSIE_HUB_ACT_MEETING_LIVE:
            settings_send_meeting_ipc(s, "hub-from-hub");
            settings_close(s);
            break;
        case ROSIE_HUB_ACT_MEETING_START:
            settings_send_meeting_ipc(s, "start");
            settings_close(s);
            break;
        case ROSIE_HUB_ACT_MEETING_SYSTEM:
            settings_send_meeting_ipc(s, "system");
            settings_close(s);
            break;
        case ROSIE_HUB_ACT_MEETING_SUBTITLES:
            settings_send_meeting_ipc(s, "subtitles-start");
            settings_close(s);
            break;
        case ROSIE_HUB_ACT_MEETING_VAULT:
            settings_send_meeting_ipc(s, "vault");
            settings_close(s);
            break;

        case ROSIE_HUB_ACT_VAULT_PRIVATE:
            settings_open_vault_dir(s, false);
            break;
        case ROSIE_HUB_ACT_VAULT_SHARED:
            settings_open_vault_dir(s, true);
            break;
        case ROSIE_HUB_ACT_VAULT_RECONCILE:
            settings_reconcile_vault_now(s);
            break;
        case ROSIE_HUB_ACT_VAULT_VERIFY_AUDIT:
            settings_verify_audit_now(s);
            break;

        case ROSIE_HUB_ACT_PROFILE_MANAGE:
            settings_reload_speakers(s);
            s->opt_idx[SET_CAT_PROFILES] = 0;
            settings_enter_settings_cat(s, SET_CAT_PROFILES, true);
            break;
        case ROSIE_HUB_ACT_PROFILE_ENROLL:
            settings_enroll_start(s);
            break;

        case ROSIE_HUB_ACT_SETTINGS_ROSIE:
            settings_enter_settings_from_hub(s, false);
            break;
        default:
            break;
    }
}

static gboolean on_key_pressed(
    GtkEventControllerKey *ctrl, guint keyval, guint keycode, GdkModifierType state, gpointer ud
) {
    (void)ctrl; (void)keycode;
    SettingsApp *s = (SettingsApp *)ud;
    if (s->closing) return TRUE;
    s->needs_redraw = true;

    /* Inline Profile Rename key handling (type name, Backspace, Ctrl+V paste, Enter save, Esc cancel) */
    if (s->rename_active) {
        if (keyval == GDK_KEY_Escape) {
            s->rename_active = false;
            settings_show_toast(s, "Rename cancelled", 1.2);
            return TRUE;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
            settings_profile_rename_commit(s);
            return TRUE;
        }
        if ((state & GDK_CONTROL_MASK) && (keyval == GDK_KEY_v || keyval == GDK_KEY_V)) {
            settings_paste_clip_for(s, CLIP_PASTE_PROF_RENAME);
            return TRUE;
        }
        if (keyval == GDK_KEY_BackSpace) {
            if (s->rename_pristine) {
                s->rename_buf[0] = '\0';
                s->rename_pristine = false;
            } else {
                size_t len = strlen(s->rename_buf);
                while (len > 0u) {
                    len--;
                    unsigned char b = (unsigned char)s->rename_buf[len];
                    s->rename_buf[len] = '\0';
                    if ((b & 0xC0u) != 0x80u) break; /* UTF-8 codepoint boundary */
                }
            }
            return TRUE;
        }
        gunichar uc = gdk_keyval_to_unicode(keyval);
        if (uc >= 0x20u && uc != 0x7fu && g_unichar_isprint(uc) && !(state & GDK_CONTROL_MASK)) {
            if (s->rename_pristine) {
                s->rename_buf[0] = '\0';
                s->rename_pristine = false;
            }
            char u8[8] = "";
            gint n = g_unichar_to_utf8(uc, u8);
            size_t cur_len = strlen(s->rename_buf);
            if (n > 0 && cur_len + (size_t)n < sizeof(s->rename_buf) - 1u) {
                memcpy(s->rename_buf + cur_len, u8, (size_t)n);
                s->rename_buf[cur_len + (size_t)n] = '\0';
            }
        }
        return TRUE;
    }

    /* Live 5s Mic Enrollment controls (Esc cancels, Enter finishes early once >= 1.5 s captured) */
    if (s->enroll_active) {
        if (keyval == GDK_KEY_Escape || keyval == GDK_KEY_q) {
            settings_enroll_cancel(s, false);
            return TRUE;
        }
        if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) && !s->enroll_saving) {
            size_t captured = 0u;
            g_mutex_lock(&s->enroll_mu);
            captured = s->enroll_pcm_len;
            g_mutex_unlock(&s->enroll_mu);
            if (captured >= 24000u) {
                settings_enroll_begin_encode(s);
            } else {
                settings_show_toast(s, "Keep speaking a moment longer…", 1.2);
            }
            return TRUE;
        }
        return TRUE;
    }

    /* 1. FLOATING OPTICAL-BLUR LIST MODAL FIRST (completely decoupled from s->editing & current_opt!) */
    if (s->blur_list.active) {
        if (keyval == GDK_KEY_Escape || keyval == GDK_KEY_q) {
            rosie_blur_list_close(&s->blur_list);
            s->editing = false;
            sync_mic_meter(s);
            return TRUE;
        }
        if (keyval == GDK_KEY_Up || keyval == GDK_KEY_k || keyval == GDK_KEY_Left || keyval == GDK_KEY_h) {
            rosie_blur_list_step(&s->blur_list, -1);
            return TRUE;
        }
        if (keyval == GDK_KEY_Down || keyval == GDK_KEY_j || keyval == GDK_KEY_Right || keyval == GDK_KEY_l) {
            rosie_blur_list_step(&s->blur_list, +1);
            return TRUE;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
            settings_blur_list_activate(s, false, false);
            return TRUE;
        }
        if (keyval == GDK_KEY_space) {
            settings_blur_list_activate(s, true, false);
            return TRUE;
        }
        if (keyval == GDK_KEY_BackSpace || keyval == GDK_KEY_Delete) {
            settings_blur_list_activate(s, false, true);
            return TRUE;
        }
        return TRUE;
    }

    /* 2. Hub Home keyboard controls */
    if (s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME) {
        if (keyval == GDK_KEY_Escape || keyval == GDK_KEY_q) {
            RosieHubBackAction ba = rosie_hub_nav_back(&s->hub_nav, false);
            if (ba == ROSIE_HUB_BACK_CLOSE) settings_close(s);
            return TRUE;
        }
        if (keyval == GDK_KEY_Tab || keyval == GDK_KEY_ISO_Left_Tab) {
            int dir = (keyval == GDK_KEY_ISO_Left_Tab || (state & GDK_SHIFT_MASK)) ? -1 : +1;
            int next = ((int)s->hub_nav.selected_pillar + dir + (int)ROSIE_HUB_PILLAR_COUNT) % (int)ROSIE_HUB_PILLAR_COUNT;
            settings_hub_switch_pillar(s, (RosieHubPillar)next, dir);
            return TRUE;
        }
        if (keyval == GDK_KEY_Left || keyval == GDK_KEY_h) {
            if (s->hub_focus_rail) {
                int next = ((int)s->hub_nav.selected_pillar - 1 + (int)ROSIE_HUB_PILLAR_COUNT) % (int)ROSIE_HUB_PILLAR_COUNT;
                settings_hub_switch_pillar(s, (RosieHubPillar)next, -1);
            } else {
                rosie_hub_nav_step_action(&s->hub_nav, -1);
            }
            return TRUE;
        }
        if (keyval == GDK_KEY_Right || keyval == GDK_KEY_l) {
            if (s->hub_focus_rail) {
                int next = ((int)s->hub_nav.selected_pillar + 1) % (int)ROSIE_HUB_PILLAR_COUNT;
                settings_hub_switch_pillar(s, (RosieHubPillar)next, +1);
            } else {
                rosie_hub_nav_step_action(&s->hub_nav, +1);
            }
            return TRUE;
        }
        if (keyval == GDK_KEY_Up || keyval == GDK_KEY_k) {
            if (s->hub_nav.selected_pillar == ROSIE_HUB_PILLAR_SETTINGS) {
                settings_enter_settings_from_hub(s, false);
            } else if (s->hub_focus_rail) {
                s->hub_focus_rail = false;
            } else {
                settings_hub_exec_action(s, rosie_hub_nav_current_action(&s->hub_nav));
            }
            return TRUE;
        }
        if (keyval == GDK_KEY_Down || keyval == GDK_KEY_j) {
            if (!s->hub_focus_rail) {
                s->hub_focus_rail = true;
            } else {
                settings_close(s);
            }
            return TRUE;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter || keyval == GDK_KEY_space) {
            if (s->hub_nav.selected_pillar == ROSIE_HUB_PILLAR_SETTINGS) {
                settings_enter_settings_from_hub(s, false);
            } else if (s->hub_focus_rail) {
                s->hub_focus_rail = false;
            } else {
                settings_hub_exec_action(s, rosie_hub_nav_current_action(&s->hub_nav));
            }
            return TRUE;
        }
        return FALSE;
    }

    bool editing_pos = (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS &&
                        s->editing && !s->blur_list.active &&
                        current_opt(s)->id == OID_POSITION);
    bool fine = ((state & GDK_SHIFT_MASK) != 0);

    /* Live Key-Chord Recorder inside Keys -> <Shortcut> (captures any Ctrl/Alt/Super/Shift + Key!) */
    if (s->editing && current_opt(s)->kind == OPT_SHORTCUT) {
        if (keyval == GDK_KEY_Control_R) { s->sc_rctrl = true; return TRUE; }
        if (keyval == GDK_KEY_Control_L) { s->sc_rctrl = false; return TRUE; }
        if (keyval == GDK_KEY_Alt_R || keyval == GDK_KEY_ISO_Level3_Shift) { s->sc_ralt = true; return TRUE; }
        if (keyval == GDK_KEY_Alt_L) { s->sc_ralt = false; return TRUE; }
        if (keyval == GDK_KEY_Shift_R) { s->sc_rshift = true; return TRUE; }
        if (keyval == GDK_KEY_Shift_L) { s->sc_rshift = false; return TRUE; }
        if (keyval == GDK_KEY_Super_L || keyval == GDK_KEY_Super_R ||
            keyval == GDK_KEY_Meta_L  || keyval == GDK_KEY_Meta_R ||
            keyval == GDK_KEY_Caps_Lock) {
            return TRUE;
        }
        RosieShortcutId sid = opt_to_shortcut_id(current_opt(s)->id);
        const RosieShortcutMeta *meta = rosie_shortcut_meta(sid);
        if (keyval == GDK_KEY_Escape) {
            if (s->cfg.audio_sound_effects) rosie_synth_play(ROSIE_SFX_HIDE, s->cfg.audio_sound_volume);
            s->editing = false;
            return TRUE;
        }
        if (keyval == GDK_KEY_BackSpace || keyval == GDK_KEY_Delete) {
            free(s->cfg.shortcuts[sid]);
            s->cfg.shortcuts[sid] = rosie_strdup("");
            rosie_config_write_key(s->config_path, "shortcuts", meta->config_key, "\"\"");
            if (s->cfg.audio_sound_effects) rosie_synth_play(ROSIE_SFX_HIDE, s->cfg.audio_sound_volume);
            s->editing = false;
            return TRUE;
        }

        uint32_t mods = ROSIE_MOD_NONE;
        if (state & GDK_CONTROL_MASK) mods |= ROSIE_MOD_CTRL | (s->sc_rctrl ? ROSIE_MOD_RCTRL_HINT : 0u);
        if (state & (GDK_ALT_MASK | GDK_META_MASK)) mods |= ROSIE_MOD_ALT | (s->sc_ralt ? ROSIE_MOD_RALT_HINT : 0u);
        if (state & GDK_SHIFT_MASK)   mods |= ROSIE_MOD_SHIFT | (s->sc_rshift ? ROSIE_MOD_RSHIFT_HINT : 0u);
        if (state & GDK_SUPER_MASK)   mods |= ROSIE_MOD_SUPER;

        const char *kname = gdk_keyval_name(gdk_keyval_to_upper(keyval));
        bool is_fn = (keyval >= GDK_KEY_F1 && keyval <= GDK_KEY_F12);
        if (kname && *kname && (mods != ROSIE_MOD_NONE || is_fn)) {
            RosieShortcutSpec sp = { .mods = mods, .valid = true };
            rosie_strlcpy(sp.key, kname, sizeof(sp.key));
            /* Normalize via parser so comma/period/etc. are canonical */
            char raw_c[96], canon[96], toml_v[112];
            rosie_shortcut_format(&sp, raw_c, sizeof(raw_c));
            if (rosie_shortcut_parse(raw_c, &sp)) {
                rosie_shortcut_format(&sp, canon, sizeof(canon));
                free(s->cfg.shortcuts[sid]);
                s->cfg.shortcuts[sid] = rosie_strdup(canon);
                snprintf(toml_v, sizeof(toml_v), "\"%s\"", canon);
                rosie_config_write_key(s->config_path, "shortcuts", meta->config_key, toml_v);
                if (s->cfg.audio_sound_effects) rosie_synth_play(ROSIE_SFX_SENT, s->cfg.audio_sound_volume);
                s->editing = false;
            }
        }
        return TRUE;
    }

    /* Direct Ctrl+C (copy host pairing link), Ctrl+V (paste & pair), & Secret Ctrl+Shift+D (dev unlock)! */
    if ((state & GDK_CONTROL_MASK) != 0) {
        if ((state & GDK_SHIFT_MASK) != 0 && (keyval == GDK_KEY_d || keyval == GDK_KEY_D)) {
            s->debug_unlocked = !s->debug_unlocked;
            settings_sync_rt_atomics(s);
            s->custom_studio  = false;
            s->editing        = false;
            if (s->debug_unlocked) {
                s->focus_rail = false;
                s->scope      = 0;
                settings_switch_category(s, 0, -1); /* HUD (index 0 in Rosie scope) */
                vox_spring_reset(&s->cat_lens, 0.0);
                s->opt_idx[0] = 7;                  /* Hidden Mascot · Dev */
                vox_spring_reset(&s->opt_spring, 7.0);
                rosie_mascot_trigger_wake(&s->debug_mascot);
            } else if (s->opt_idx[0] >= kCategories[0].opt_count) {
                s->opt_idx[0] = kCategories[0].opt_count - 1;
                if (s->cat_idx == 0) vox_spring_reset(&s->opt_spring, (double)s->opt_idx[0]);
            }
            sync_mic_meter(s);
            return TRUE;
        }
        OptId cur_id = current_opt(s)->id;
        if ((keyval == GDK_KEY_c || keyval == GDK_KEY_C) &&
            (cur_id == OID_PAIR_HOST || cur_id == OID_SRV_ENABLED)) {
            s->pair_host_idx = 0;
            settings_exec_pair_host(s);
            return TRUE;
        }
        if ((keyval == GDK_KEY_v || keyval == GDK_KEY_V) &&
            (cur_id == OID_PAIR_REMOTE || cur_id == OID_HW_TIER)) {
            settings_paste_and_pair(s);
            return TRUE;
        }
    }

    /* Real-Time Custom Theme Studio controls (pure arrow keys + 1/2/3/Tab/Enter/Esc!) */
    if (s->editing && s->custom_studio) {
        if (keyval == GDK_KEY_Escape || keyval == GDK_KEY_q) {
            custom_theme_flush_save(s);
            s->custom_studio = false;
            return TRUE;
        }
        if (keyval == GDK_KEY_1 || keyval == GDK_KEY_KP_1) { s->custom_stop = 0; return TRUE; }
        if (keyval == GDK_KEY_2 || keyval == GDK_KEY_KP_2) { s->custom_stop = 1; return TRUE; }
        if (keyval == GDK_KEY_3 || keyval == GDK_KEY_KP_3) { s->custom_stop = 2; return TRUE; }
        if (keyval == GDK_KEY_Tab || keyval == GDK_KEY_ISO_Left_Tab ||
            keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter || keyval == GDK_KEY_space) {
            int dir = (keyval == GDK_KEY_ISO_Left_Tab || (state & GDK_SHIFT_MASK)) ? -1 : +1;
            s->custom_stop = (s->custom_stop + dir + 3) % 3;
            custom_theme_flush_save(s);
            return TRUE;
        }
        if (keyval == GDK_KEY_Left || keyval == GDK_KEY_h) {
            custom_studio_step_channel(s, -1, fine);
            return TRUE;
        }
        if (keyval == GDK_KEY_Right || keyval == GDK_KEY_l) {
            custom_studio_step_channel(s, +1, fine);
            return TRUE;
        }
        if (keyval == GDK_KEY_Up || keyval == GDK_KEY_k) {
            if (s->custom_row < 3) s->custom_row++;
            return TRUE;
        }
        if (keyval == GDK_KEY_Down || keyval == GDK_KEY_j) {
            if (s->custom_row > 0) {
                s->custom_row--;
            } else {
                custom_theme_flush_save(s);
                s->custom_studio = false;
            }
            return TRUE;
        }
        return TRUE;
    }

    /* Interactive Voice-Mapping Tuner controls inside HUD -> Captions (↑/↓ rows, ←/→ live tune!) */
    if (s->editing && current_opt(s)->id == OID_CAPTIONS) {
        if (keyval == GDK_KEY_Escape || keyval == GDK_KEY_q ||
            keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
            cap_tuner_flush_save(s);
            s->editing = false;
            sync_mic_meter(s);
            return TRUE;
        }
        if (keyval == GDK_KEY_Left || keyval == GDK_KEY_h)  { cap_tuner_step(s, -1); return TRUE; }
        if (keyval == GDK_KEY_Right || keyval == GDK_KEY_l) { cap_tuner_step(s, +1); return TRUE; }
        if (keyval == GDK_KEY_Up || keyval == GDK_KEY_k) {
            if (s->cap_row < 3) s->cap_row++;
            return TRUE;
        }
        if (keyval == GDK_KEY_Down || keyval == GDK_KEY_j) {
            if (s->cap_row > 0) {
                s->cap_row--;
            } else {
                cap_tuner_flush_save(s);
                s->editing = false;
                sync_mic_meter(s);
            }
            return TRUE;
        }
        return TRUE;
    }

    if (keyval == GDK_KEY_Tab || keyval == GDK_KEY_ISO_Left_Tab) {
        /* Tab cleanly toggles between Scope 0 (Rosie UX) and Scope 1 (System Engine)! */
        settings_switch_scope(s);
        return TRUE;
    }

    if (keyval == GDK_KEY_Escape || keyval == GDK_KEY_q) {
        RosieHubBackAction ba = rosie_hub_nav_back(&s->hub_nav, s->editing);
        if (ba == ROSIE_HUB_BACK_EXIT_EDIT) {
            s->editing = false;
            sync_mic_meter(s);
        } else if (ba == ROSIE_HUB_BACK_TO_HOME) {
            custom_theme_flush_save(s);
            cap_tuner_flush_save(s);
            s->custom_studio  = false;
            s->editing        = false;
            s->hub_focus_rail = false;
            vox_spring_reset(&s->hub_act_spring, (double)s->hub_nav.selected_action);
            s->pill_kick.velocity += 105.0;
            if (s->cfg.audio_sound_effects) {
                settings_play_sfx_throttled(s, ROSIE_SFX_HIDE, s->cfg.audio_sound_volume * 0.75);
            }
            settings_refresh_hub_status(s, false);
            sync_mic_meter(s);
        } else {
            settings_close(s);
        }
        return TRUE;
    }

    if (keyval == GDK_KEY_Left || keyval == GDK_KEY_h) {
        if (editing_pos) {
            settings_move_position_2d(s, -1, 0);
        } else if (s->editing) {
            settings_step_value(s, -1);
        } else if (s->focus_rail) {
            int st = scope_cat_start(s->scope);
            int sc = scope_cat_count(s->scope);
            int li = ((s->cat_idx - st) - 1 + sc) % sc;
            settings_switch_category(s, st + li, -1);
        } else {
            int n = cat_visible_opt_count(s, s->cat_idx);
            s->opt_idx[s->cat_idx] = (s->opt_idx[s->cat_idx] - 1 + n) % n;
            s->spk_remove_armed = false;
        }
        return TRUE;
    }

    if (keyval == GDK_KEY_Right || keyval == GDK_KEY_l) {
        if (editing_pos) {
            settings_move_position_2d(s, +1, 0);
        } else if (s->editing) {
            settings_step_value(s, +1);
        } else if (s->focus_rail) {
            int st = scope_cat_start(s->scope);
            int sc = scope_cat_count(s->scope);
            int li = ((s->cat_idx - st) + 1) % sc;
            settings_switch_category(s, st + li, +1);
        } else {
            int n = cat_visible_opt_count(s, s->cat_idx);
            s->opt_idx[s->cat_idx] = (s->opt_idx[s->cat_idx] + 1) % n;
            s->spk_remove_armed = false;
        }
        return TRUE;
    }

    if (keyval == GDK_KEY_Up || keyval == GDK_KEY_k) {
        if (editing_pos) {
            settings_move_position_2d(s, 0, -1);
            return TRUE;
        }
        if (s->editing) {
            /* Pressing ↑ inside HUD -> Theme opens the Real-Time Custom Theme Studio (cloning active palette if needed!) */
            if (current_opt(s)->id == OID_THEME) {
                custom_theme_enter(s);
                sync_mic_meter(s);
            }
            return TRUE;
        }
        if (s->focus_rail) {
            s->focus_rail = false;
            return TRUE;
        }
        settings_activate_current_opt(s, false);
        return TRUE;
    }

    if ((keyval == GDK_KEY_BackSpace || keyval == GDK_KEY_Delete) &&
        s->editing && current_opt(s)->id == OID_AG_SKILLS) {
        settings_exec_skill_delete(s);
        return TRUE;
    }

    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter || keyval == GDK_KEY_space) {
        if (s->editing) {
            OptId cid = current_opt(s)->id;
            if (cid == OID_AG_SKILLS) {
                settings_exec_skill_action(s);
                return TRUE;
            }
            if (cid == OID_PAIR_HOST) {
                settings_exec_pair_host(s);
                return TRUE;
            }
            if (cid == OID_PAIR_REMOTE) {
                settings_exec_pair_remote(s);
                return TRUE;
            }
            if (cid == OID_SRV_PQ_PIN) {
                settings_exec_pq_pin(s);
                return TRUE;
            }
            /* Pressing Enter on "Custom" inside HUD -> Theme launches the Real-Time Custom Theme Studio! */
            if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) &&
                cid == OID_THEME &&
                (int)lrint(opt_get_value(s, OID_THEME)) == 6) {
                custom_theme_enter(s);
                sync_mic_meter(s);
                return TRUE;
            }
            if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
                s->editing = false;
                sync_mic_meter(s);
            }
            return TRUE;
        }
        if (s->focus_rail) {
            s->focus_rail = false;
            return TRUE;
        }
        settings_activate_current_opt(s, true);
        return TRUE;
    }

    if (keyval == GDK_KEY_Down || keyval == GDK_KEY_j) {
        if (editing_pos) {
            settings_move_position_2d(s, 0, +1);
            return TRUE;
        }
        if (s->editing) {
            s->editing = false;
            sync_mic_meter(s);
        } else if (!s->focus_rail) {
            s->focus_rail = true;
        } else {
            RosieHubBackAction ba = rosie_hub_nav_back(&s->hub_nav, false);
            if (ba == ROSIE_HUB_BACK_TO_HOME) {
                s->hub_focus_rail = false;
                vox_spring_reset(&s->hub_act_spring, (double)s->hub_nav.selected_action);
                s->pill_kick.velocity += 95.0;
                settings_refresh_hub_status(s, false);
            } else {
                settings_close(s);
            }
        }
        return TRUE;
    }

    return FALSE;
}

static gboolean on_scroll(GtkEventControllerScroll *ctrl, double dx, double dy, gpointer ud) {
    (void)ctrl;
    SettingsApp *s = (SettingsApp *)ud;
    if (!s || s->enroll_active) return TRUE;
    s->needs_redraw = true;
    int dir = (dy > 0.0 || dx > 0.0) ? +1 : -1;
    if (s->blur_list.active) {
        rosie_blur_list_step(&s->blur_list, dir);
    } else if (s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME) {
        if (s->hub_focus_rail) {
            int next = ((int)s->hub_nav.selected_pillar + dir + (int)ROSIE_HUB_PILLAR_COUNT) % (int)ROSIE_HUB_PILLAR_COUNT;
            settings_hub_switch_pillar(s, (RosieHubPillar)next, dir);
        } else {
            rosie_hub_nav_step_action(&s->hub_nav, dir);
        }
    } else if (s->editing && s->custom_studio) {
        custom_studio_step_channel(s, dir, false);
    } else if (s->editing && current_opt(s)->id == OID_CAPTIONS) {
        cap_tuner_step(s, dir);
    } else if (s->editing) {
        settings_step_value(s, dir);
    } else if (s->focus_rail) {
        int st = scope_cat_start(s->scope);
        int sc = scope_cat_count(s->scope);
        int li = ((s->cat_idx - st) + dir + sc) % sc;
        settings_switch_category(s, st + li, dir);
    } else {
        int n = cat_visible_opt_count(s, s->cat_idx);
        s->opt_idx[s->cat_idx] = (s->opt_idx[s->cat_idx] + dir + n) % n;
        s->spk_remove_armed = false;
    }
    return TRUE;
}

static void on_overlay_click(GtkGestureClick *g, int n_press, double x, double y, gpointer ud) {
    (void)g; (void)n_press;
    SettingsApp *s = (SettingsApp *)ud;
    if (!s || s->enroll_active) return;
    s->needs_redraw = true;
    if (s->blur_list.active) {
        int hit = rosie_blur_list_hit_test(&s->blur_list, x, y);
        if (hit >= 0) {
            s->blur_list.sel_idx = hit;
            settings_blur_list_activate(s, false, false);
        }
        return;
    }
    if (s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME) {
        if (s->hub_act_slot_cnt > 0 && fabs(y - s->hub_act_slot_y) <= 28.0) {
            int best = -1;
            double best_d = 92.0;
            for (int i = 0; i < s->hub_act_slot_cnt; i++) {
                double d = fabs(x - s->hub_act_slot_cx[i]);
                if (d < best_d) { best_d = d; best = i; }
            }
            if (best >= 0) {
                s->hub_nav.selected_action = best;
                s->hub_focus_rail = false;
                settings_hub_exec_action(s, rosie_hub_nav_current_action(&s->hub_nav));
            }
        }
        return;
    }
    if (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS && !s->editing &&
        s->opt_slot_cnt > 0 && fabs(y - s->opt_slot_y) <= 32.0) {
        int best = -1;
        double best_d = 82.0;
        for (int i = 0; i < s->opt_slot_cnt; i++) {
            double d = fabs(x - s->opt_slot_cx[i]);
            if (d < best_d) { best_d = d; best = i; }
        }
        if (best >= 0) {
            s->focus_rail = false;
            if (best == s->opt_idx[s->cat_idx]) {
                settings_activate_current_opt(s, true);
            } else {
                s->opt_idx[s->cat_idx] = best;
                s->spk_remove_armed = false;
            }
        }
    }
}

static void on_rail_click(GtkGestureClick *g, int n_press, double x, double y, gpointer ud) {
    (void)n_press; (void)y;
    SettingsApp *s = (SettingsApp *)ud;
    if (!s) return;
    gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
    s->needs_redraw = true;
    if (s->enroll_active) {
        settings_enroll_cancel(s, false);
        return;
    }
    if (s->blur_list.active) {
        rosie_blur_list_close(&s->blur_list);
        s->editing = false;
        sync_mic_meter(s);
        return;
    }
    int w = gtk_widget_get_width(s->rail_area);
    if (w <= 0) return;

    if (s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME) {
        int best = 0;
        double best_d = 1e9;
        for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
            double d = fabs(x - s->hub_slot_cx[i]);
            if (d < best_d) { best_d = d; best = i; }
        }
        if (best == (int)ROSIE_HUB_PILLAR_SETTINGS) {
            settings_enter_settings_from_hub(s, false);
        } else {
            int dir = (best >= (int)s->hub_nav.selected_pillar) ? +1 : -1;
            s->hub_focus_rail = false;
            settings_hub_switch_pillar(s, (RosieHubPillar)best, dir);
        }
        return;
    }

    if (!s->editing) {
        /* Clicking the right-side `System ⇥` / `Rosie ⇥` switcher flips scopes immediately! */
        if (s->scope_btn_x0 > 0.0 && x >= s->scope_btn_x0) {
            settings_switch_scope(s);
            return;
        }
        /* Hit-test against exact proportional category centers in active scope */
        int st = scope_cat_start(s->scope);
        int sc = scope_cat_count(s->scope);
        int best = st;
        double best_d = 1e9;
        for (int li = 0; li < sc; li++) {
            int gi = st + li;
            double d = fabs(x - s->cat_slot_cx[gi]);
            if (d < best_d) { best_d = d; best = gi; }
        }
        int dir = (best >= s->cat_idx) ? +1 : -1;
        s->focus_rail = false;
        settings_switch_category(s, best, dir);
    } else if (s->custom_studio) {
        double tx0 = 84.0, tw = (double)w - 178.0;
        if (x < tx0) {
            /* Clicking left channel label cycles Hue -> Sat -> Light! */
            s->custom_row = (s->custom_row + 1) % 3;
        } else if (tw > 40.0 && x <= tx0 + tw + 10.0) {
            double frac = CLAMP((x - tx0) / tw, 0.0, 1.0);
            int si = CLAMP(s->custom_stop, 0, 2);
            int ch = CLAMP(s->custom_row, 0, 2);
            if      (ch == 0) s->custom_h[si] = frac * 360.0;
            else if (ch == 1) s->custom_s[si] = frac;
            else              s->custom_l[si] = 0.20 + frac * 0.65;
            if (s->custom_row == 3) s->custom_row = 0;
            custom_theme_sync_cfg(s);
            s->custom_dirty   = true;
            s->custom_save_at = s->anim_time + 0.12;
        } else {
            /* Clicking right hex cycles Color Stop 1 -> 2 -> 3 */
            s->custom_stop = (s->custom_stop + 1) % 3;
            custom_theme_flush_save(s);
        }
    } else if (current_opt(s)->id == OID_CAPTIONS) {
        double tx0 = 92.0, tw = (double)w - 184.0;
        if (x < tx0 || x > tx0 + tw + 10.0) {
            s->cap_row = (s->cap_row + 1) % 4;
        } else if (s->cap_row == 0 && tw > 40.0) {
            int idx = CLAMP((int)((x - tx0) / (tw / 3.0)), 0, 2);
            s->cfg.preview_expressive = (VoxExpressiveMode)idx;
            s->cap_dirty = true;
            s->cap_save_at = s->anim_time + 0.12;
        } else if (tw > 40.0) {
            double frac = CLAMP((x - tx0) / tw, 0.0, 1.0);
            if (s->cap_row == 1) {
                double v = round(10.0 + frac * 14.0);
                if (v > s->cfg.preview_expr_max_px - 3.0) v = s->cfg.preview_expr_max_px - 3.0;
                s->cfg.preview_expr_min_px = CLAMP(v, 10.0, 24.0);
            } else if (s->cap_row == 2) {
                double v = round(18.0 + frac * 28.0);
                if (v < s->cfg.preview_expr_min_px + 3.0) v = s->cfg.preview_expr_min_px + 3.0;
                s->cfg.preview_expr_max_px = CLAMP(v, 18.0, 46.0);
            } else {
                s->cfg.preview_expr_curve = CLAMP(round((0.4 + frac * 1.6) * 10.0) / 10.0, 0.4, 2.0);
            }
            s->cap_dirty = true;
            s->cap_save_at = s->anim_time + 0.12;
        }
    } else {
        const SettingOpt *opt = current_opt(s);
        if (opt->kind == OPT_SLIDER) {
            double tx0 = 128.0, tw = (double)w - 216.0;
            if (tw > 40.0) {
                double frac = CLAMP((x - tx0) / tw, 0.0, 1.0);
                double raw  = opt->min_v + frac * (opt->max_v - opt->min_v);
                double snapped = opt->min_v + round((raw - opt->min_v) / opt->step_v) * opt->step_v;
                settings_save_and_apply(s, opt, snapped);
            }
        } else {
            settings_step_value(s, (x >= (double)w * 0.5) ? +1 : -1);
        }
    }
}

static void on_activate(GtkApplication *app, gpointer ud) {
    SettingsApp *s = (SettingsApp *)ud;
    s->app = app;

    g_autofree char *css = vox_dock_build_pill_css(&s->theme, "settings-pill");
    s->css_provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(s->css_provider, css);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(s->css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );

    s->win = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(s->win), "rosie-settings");
    gtk_window_set_decorated(GTK_WINDOW(s->win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(s->win), FALSE);

    gtk_layer_init_for_window(GTK_WINDOW(s->win));
    gtk_layer_set_layer(GTK_WINDOW(s->win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    /* Matches Hyprland's frosted glass blur layerrule (`match:namespace rosie-hud`)! */
    gtk_layer_set_namespace(GTK_WINDOW(s->win), "rosie-hud");
    gtk_layer_set_keyboard_mode(GTK_WINDOW(s->win), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(s->win), -1);

    s->overlay = gtk_overlay_new();
    s->bg_area = settings_glow_canvas_new(s);
    gtk_overlay_set_child(GTK_OVERLAY(s->overlay), s->bg_area);

    s->wrapper   = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    s->rail_pill = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(s->rail_pill, "settings-pill");
    gtk_widget_set_size_request(s->rail_pill, s->last_pill_req_w > 0 ? s->last_pill_req_w : (int)SET_PILL_HUB_W, SET_PILL_H);

    s->rail_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(s->rail_area, TRUE);
    gtk_widget_set_vexpand(s->rail_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(s->rail_area), on_draw_rail, s, NULL);

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", G_CALLBACK(on_rail_click), s);
    gtk_widget_add_controller(s->rail_area, GTK_EVENT_CONTROLLER(click));

    gtk_box_append(GTK_BOX(s->rail_pill), s->rail_area);
    gtk_box_append(GTK_BOX(s->wrapper), s->rail_pill);
    gtk_overlay_add_overlay(GTK_OVERLAY(s->overlay), s->wrapper);
    gtk_window_set_child(GTK_WINDOW(s->win), s->overlay);

    GtkGesture *ov_click = gtk_gesture_click_new();
    g_signal_connect(ov_click, "pressed", G_CALLBACK(on_overlay_click), s);
    gtk_widget_add_controller(s->overlay, GTK_EVENT_CONTROLLER(ov_click));

    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key_pressed), s);
    gtk_widget_add_controller(s->win, key);

    GtkEventController *scr = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    g_signal_connect(scr, "scroll", G_CALLBACK(on_scroll), s);
    gtk_widget_add_controller(s->win, scr);

    settings_apply_position(s);
    s->tick_id = gtk_widget_add_tick_callback(s->win, on_settings_tick, s, NULL);
    gtk_window_present(GTK_WINDOW(s->win));
}

static gboolean on_sigterm(gpointer ud) {
    SettingsApp *s = (SettingsApp *)ud;
    settings_close(s);
    return G_SOURCE_CONTINUE; /* removed explicitly on exit in vox_settings_run */
}

int vox_settings_run_ex(const char *config_path, bool start_in_settings) {
    SettingsApp s;
    memset(&s, 0, sizeof(s));
    g_mutex_init(&s.probe_mu);
    g_mutex_init(&s.mascot_mu);
    g_mutex_init(&s.enroll_mu);
    g_mutex_init(&s.iot_disc_mu);
    rosie_mascot_init(&s.debug_mascot, 0);
    const char *dbg_env = g_getenv("ROSIE_DEBUG");
    s.debug_unlocked = (dbg_env && g_strcmp0(dbg_env, "1") == 0);
    s.config_path = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_paths_init(&s.paths);

    /* Disarm any simultaneous RCtrl+RAlt 2-key recording bind (55ms chord window) AND
     * cancel an accidental just-started recording so Settings never double-draws or pauses media!
     */
    char chord_ts[32];
    snprintf(chord_ts, sizeof(chord_ts), "%" G_GINT64_FORMAT, g_get_monotonic_time());
    vox_write_atomic(s.paths.lang_chord, chord_ts);
    if (vox_asr_backend()->get_state(&s.paths) == VOX_ASR_RECORDING) {
        vox_asr_backend()->cancel_recording();
    }

    /* Single-instance toggle: pressing Ctrl+Alt+, again cleanly closes an open Rosie Menu / Settings HUD! */
    g_autofree char *pid_file = g_build_filename(s.paths.dir, "settings.pid", NULL);
    g_autofree char *old_pid_s = vox_read_trimmed(pid_file);
    if (old_pid_s && *old_pid_s) {
        pid_t old_pid = (pid_t)strtol(old_pid_s, NULL, 10);
        if (old_pid > 1 && old_pid != getpid() && kill(old_pid, 0) == 0) {
            kill(old_pid, SIGTERM);
            g_free(s.config_path);
            vox_paths_clear(&s.paths);
            g_mutex_clear(&s.enroll_mu);
            g_mutex_clear(&s.iot_disc_mu);
            g_mutex_clear(&s.mascot_mu);
            g_mutex_clear(&s.probe_mu);
            return 0;
        }
    }
    char my_pid[32];
    snprintf(my_pid, sizeof(my_pid), "%d", (int)getpid());
    vox_write_atomic(pid_file, my_pid);

    vox_config_load(&s.cfg, s.config_path, NULL, NULL);
    s.cancellable  = g_cancellable_new();
    s.needs_redraw = true;
    settings_sync_rt_atomics(&s);

    /* Resolve local data dir, speakers.json, bridge.token, and iot.json cleanly! */
    {
        char *ud = rosie_user_data_dir();
        if (ud) {
            char *dd = rosie_fs_join(ud, "rosie");
            if (dd) { rosie_strlcpy(s.data_dir, dd, sizeof(s.data_dir)); free(dd); }
            free(ud);
        }
        char *sp = rosie_spk_vault_default_path();
        if (sp) { rosie_strlcpy(s.spk_vault_path, sp, sizeof(s.spk_vault_path)); free(sp); }
        char *bt = rosie_cu_bridge_default_token_path();
        if (bt) { rosie_strlcpy(s.bridge_token_path, bt, sizeof(s.bridge_token_path)); free(bt); }
        char *ip = rosie_iot_config_default_path();
        if (ip) { rosie_strlcpy(s.iot_path, ip, sizeof(s.iot_path)); free(ip); }
    }
    rosie_spk_vault_init(&s.spk_vault);
    settings_reload_speakers(&s);
    rosie_iot_config_init(&s.iot_cfg);
    (void)rosie_iot_config_load(s.iot_path, &s.iot_cfg);
    rosie_hub_nav_init(&s.hub_nav, start_in_settings);
    rosie_hub_status_init(&s.hub_status);
    settings_refresh_hub_status(&s, false);
    if (!start_in_settings) {
        const char *env_pillar = getenv("ROSIE_HUB_PILLAR");
        if (env_pillar && rosie_str_ieq(env_pillar, "meeting")) {
            rosie_hub_nav_select_pillar(&s.hub_nav, ROSIE_HUB_PILLAR_MEETING);
        }
    }

    settings_scan_main_models(&s);
    settings_scan_vlms(&s);
    settings_scan_tts_engines(&s);
    settings_scan_voices(&s);
    settings_scan_skills(&s);
    s.list_dock = vox_dock_renderer_new();
    rosie_blur_list_init(&s.blur_list);
    g_autofree char *colors_path = vox_theme_colors_path();
    vox_theme_load(&s.theme, colors_path);
    s.active_lang = vox_active_language(&s.paths, &s.cfg);
    rosie_hw_probe(&s.hw);

    s.scope            = 0; /* Rosie UX scope */
    s.scope_cat[0]     = 0; /* HUD */
    s.scope_cat[1]     = SET_ROSIE_CATS; /* Models */
    s.focus_rail       = false;
    s.hub_focus_rail   = false;
    s.editing          = false;
    s.cat_idx          = 0; /* HUD */
    s.prev_cat_idx     = 0;
    s.prev_opt_val     = 0.0;
    s.cat_swap_dir     = +1;
    s.hub_prev_pillar  = (int)s.hub_nav.selected_pillar;
    s.hub_prev_act_val = 0.0;
    s.hub_swap_dir     = +1;
    s.last_edge_margin = -1;
    double init_pill_w = start_in_settings ? SET_PILL_BROWSE_W_ROSIE : SET_PILL_HUB_W;
    s.last_pill_req_w  = (int)init_pill_w;

    s.glow_rgba        = (uint8_t *)g_malloc0((size_t)SET_GLOW_TEX_W * (size_t)SET_GLOW_TEX_H * 4U);

    vox_spring_init(&s.enter_spring,    0.0, 240.0, 32.0);
    vox_spring_init(&s.hub_spring,      start_in_settings ? 1.0 : 0.0, 230.0, 31.0);
    for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
        vox_spring_init(&s.hub_pillar_glow[i], ((int)s.hub_nav.selected_pillar == i) ? 1.0 : 0.0, 125.0, 22.5);
    }
    vox_spring_init(&s.hub_pillar_lens, (double)s.hub_nav.selected_pillar, 115.0, 21.5);
    vox_spring_init(&s.hub_act_spring,  0.0, 260.0, 33.0);
    vox_spring_init(&s.hub_swap_spring, 1.0, 290.0, 35.0);
    for (int i = 0; i < SET_CAT_COUNT; i++) {
        vox_spring_init(&s.cat_glow[i], (i == s.cat_idx) ? 1.0 : 0.0, 125.0, 22.5);
    }
    vox_spring_init(&s.cat_lens,             0.0, 115.0, 21.5);
    vox_spring_init(&s.cat_swap_spring,      1.0, 290.0, 35.0);
    vox_spring_init(&s.focus_spring,         1.0, 260.0, 33.0);
    vox_spring_init(&s.opt_spring,           0.0, 260.0, 33.0);
    vox_spring_init(&s.edit_spring,          0.0, 250.0, 32.0);
    vox_spring_init(&s.custom_studio_spring, 0.0, 210.0, 29.0);
    vox_spring_init(&s.custom_stop_lens,     0.0, 130.0, 22.5);
    vox_spring_init(&s.pill_w_spring,        init_pill_w, 220.0, 30.0);
    vox_spring_init(&s.pill_kick,            0.0, 120.0, 18.5);
    vox_spring_init(&s.choice_spring,        0.0, 260.0, 33.0);
    vox_spring_init(&s.meter_spring,         0.0, 320.0, 28.0);
    custom_theme_seed_from_active(&s);
    atomic_store(&s.mic_db_milli, -7000);

    guint sig_id = g_unix_signal_add(SIGTERM, on_sigterm, &s);
    GtkApplication *app = gtk_application_new("dev.rosie.settings", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &s);
    int status = g_application_run(G_APPLICATION(app), 0, NULL);

    /* Cancel async clipboard reads, stop mic, and join ALL worker threads before freeing! */
    atomic_store(&s.shutting_down, true);
    atomic_store(&s.enroll_cancel, true);
    atomic_store(&s.enroll_capturing, false);
    if (s.mic_stream) {
        vox_audio_backend()->stop(s.mic_stream);
        s.mic_stream = NULL;
    }
    if (s.cancellable) {
        g_cancellable_cancel(s.cancellable);
        g_clear_object(&s.cancellable);
    }
    if (s.enroll_thread) {
        g_thread_join(s.enroll_thread);
        s.enroll_thread = NULL;
    }
    if (s.iot_disc_thread) {
        g_thread_join(s.iot_disc_thread);
        s.iot_disc_thread = NULL;
    }
    if (s.probe_thread) {
        g_thread_join(s.probe_thread);
        s.probe_thread = NULL;
    }
    if (s.models_thread) {
        g_thread_join(s.models_thread);
        s.models_thread = NULL;
    }
    if (s.enroll_pcm) {
        rosie_secure_zero(s.enroll_pcm, s.enroll_pcm_cap * sizeof(float));
        free(s.enroll_pcm);
        s.enroll_pcm = NULL;
    }

    settings_cancel_tts_preview(&s);
    if (sig_id) g_source_remove(sig_id);
    unlink(pid_file);
    clear_text_cache(&s);
    g_clear_pointer(&s.mist_surf, cairo_surface_destroy);
    g_clear_pointer(&s.aura_mask, cairo_surface_destroy);
    g_clear_pointer(&s.glow_rgba, g_free);
    if (s.css_provider) {
        GdkDisplay *disp = gdk_display_get_default();
        if (disp) {
            gtk_style_context_remove_provider_for_display(disp, GTK_STYLE_PROVIDER(s.css_provider));
        }
        g_clear_object(&s.css_provider);
    }
    g_object_unref(app);
    g_free(s.active_lang);
    g_free(s.config_path);
    vox_dock_renderer_free(s.list_dock);
    free(s.skills_store);
    rosie_spk_vault_clear(&s.spk_vault);
    rosie_iot_config_clear(&s.iot_cfg);
    rosie_iot_config_clear(&s.iot_disc_out_cfg);
    vox_config_clear(&s.cfg);
    vox_paths_clear(&s.paths);
    g_mutex_clear(&s.iot_disc_mu);
    g_mutex_clear(&s.enroll_mu);
    g_mutex_clear(&s.mascot_mu);
    g_mutex_clear(&s.probe_mu);
    return status;
}

int vox_settings_run(const char *config_path) {
    return vox_settings_run_ex(config_path, false);
}
