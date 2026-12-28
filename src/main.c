/* rosie — Thin CLI entrypoint dispatching to HUD daemon or utility subcommands. */
#include "asr/asr.h"
#include "audio/audio.h"
#include "cli/commands.h"
#include "config.h"
#include "core/rosie_cu_bridge.h"
#include "hud.h"
#include "llm/llm.h"
#include "mascot_lab.h"
#include "cu/cu_radar.h"
#include "preview/preview.h"
#include "wake/wake.h"

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static void print_help(void) {
    printf(
        "Rosie — Native C17 ambient-glow Wayland HUD & local dictation companion\n"
        "Compiled backends: ASR=%s | LLM=%s | AUDIO=%s | PREVIEW=%s | WAKE=%s\n\n"
        "Usage: rosie [SUBCOMMAND] [OPTIONS]\n\n"
        "Subcommands:\n"
        "  daemon                  Run the floating Wayland overlay HUD (default)\n"
        "  preview                 Visually showcase all HUD states without recording\n"
        "  mascot-lab              Live mic-reactive side-by-side mascot experiment\n"
        "  postprocess             Clean raw dictation from stdin (guard + commands + snippets + LLM)\n"
        "  edit [toggle|start|cancel]  Voice Edit: transform highlighted selection by voice\n"
        "  translate [toggle|start|cancel]  One-pass speech-to-translated-text (0 extra VRAM)\n"
        "  meeting [hub|start|system|status|stop|pause|bookmark|note|ask|miss|subtitles|pick|list|show|search|tasks|export|delete|rename-speaker|speakers|transcribe <file>]\n"
        "                          Local dual-track Meeting, Neural Speaker ID & Vault (no cloud bot)\n"
        "  agent [hub|run <goal>|status|reply <msg>|steer <note>|look [q]|approve|deny|pause|resume|stop]\n"
        "                          Live Hybrid Desktop Agent (Gemma 4 + AT-SPI2 + Vulkan + Voice)\n"
        "  chat [start|end|<msg>]  Continuous hands-free voice chat with background task handoff\n"
        "  speak \"<text>\" [voice]  Speak text aloud locally via Supertonic-3 ONNX TTS (0 MB VRAM)\n"
        "  vocab [list|add <word>|rm <word>]  Manage personal spelling vocabulary\n"
        "  snippet [list|add <key> <text>|rm <key>]  Manage 0 ms voice text macros\n"
        "  pause <action>          Session control: ptt-start | ptt-stop | rctrl-tap | toggle | submit | cancel\n"
        "  paste-last              Re-paste the most recent dictation into the focused window\n"
        "  post-output             Reset compositor submap and press Return when submitted via Enter\n"
        "  notice [title] [body]   Route a notification (or SWAYNC_* env) to the HUD\n"
        "  lang [toggle|primary|secondary|get]    Switch active spoken language with HUD animation\n"
        "  history [pick|paste <N>|--json|clear]  Browse, fuzzy-pick & paste, or clear history\n"
        "  menu | hub              Open the 144 Hz Rosie Main Menu Hub (Chat · Meeting · Vault · Profiles · Settings)\n"
        "  settings [--direct]     Open Rosie Menu Hub (or jump straight to Settings with --direct)\n"
        "  skill [list|show|toggle|rm|dir|save|refine]  Manage Semantic Markdown voice skills\n"
        "  workflow [list|show|new|run|dry-run|resume|stop|pick-web|pick-native|schedule|status|rm]\n"
        "                          Deterministic hybrid browser/desktop workflows & voice studio\n"
        "  identity [list|role <name> <owner|trusted|contact>|prefs <name> <lang> [voice]]\n"
        "                          Manage speaker RBAC roles & personal voice preferences\n"
        "  vault search <query>    Search personal & shared Drop-Vault with hard path-jail authz\n"
        "  os [known-dir|terminal-plan|deeplink]  Cross-platform OS folders, terminals & deep-links\n"
        "  sys [caps|<sys.verb> [a1] [a2] [--confirm]]  Universal 10-domain OS control plane\n"
        "  audit [verify]          Verify SHA-256 hash-chained tamper-evident audit log\n"
        "  pqc self-test           Run live FIPS 203 ML-KEM-768, X25519, AES-256-GCM & Argon2id test\n"
        "  wake [status|toggle|on|off|setup]      Manage opt-in local wake-word listener\n"
        "  pair [connect <uri>|rotate]            Show TLS 1.3 server pairing URI/QR or connect client\n"
        "  models [status|remove]                 Inspect or remove local cached GGUF models\n"
        "  doctor                  Check ASR, LLM latency, preview, wake-word, and Wayland tools\n"
        "  init                    Generate ~/.config/rosie/config.toml & print next steps\n\n"
        "Options (daemon / preview / doctor / init / postprocess / pause):\n"
        "  --config <path>         Path to rosie config.toml (also --config=<path>; accepted anywhere)\n"
        "  --position <pos>        bottom-center | bottom-left | bottom-right |\n"
        "                          top-center | top-left | top-right | center\n"
        "  --palette <name>        rose | gemini | matugen | aurora | sunset | custom\n"
        "  --                      End of options (pass remaining args verbatim)\n"
        "  -h, --help              Show this help\n",
        vox_asr_backend()->name,
        vox_llm_backend()->name,
        vox_audio_backend()->name,
        vox_preview_backend()->name,
        vox_wake_backend()->name
    );
}

/* Match `--name` or `--name=value`. Returns true on match; `*inline_val` set for `=value` form. */
static bool match_long_opt(const char *arg, const char *name, const char **inline_val) {
    size_t n = strlen(name);
    if (strncmp(arg, name, n) != 0) return false;
    if (arg[n] == '\0') { *inline_val = NULL; return true; }
    if (arg[n] == '=')  { *inline_val = arg + n + 1; return true; }
    return false;
}

/* Join `v[from..to)` with single spaces into `out` (always NUL-terminated, truncates safely). */
static void join_args(const char *const *v, int from, int to, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    size_t pos = 0u;
    for (int i = from; i < to; i++) {
        if (!v[i]) continue;
        if (pos > 0u && pos + 1u < cap) out[pos++] = ' ';
        size_t alen = strlen(v[i]);
        if (pos + alen >= cap) alen = cap - 1u - pos;
        memcpy(out + pos, v[i], alen);
        pos += alen;
        out[pos] = '\0';
        if (pos + 1u >= cap) break;
    }
}

#define ROSIE_MAX_CLI_ARGS 256

int main(int argc, char **argv) {
    /* Cap glibc per-thread malloc arenas before spawning GTK/ONNX/llama worker threads. */
    rosie_mem_configure_arenas();
    /* Never die on broken client sockets/pipes (control socket, WebSockets, bridges, wl-copy). */
    signal(SIGPIPE, SIG_IGN);

    /* Zero-overhead Native Messaging host mode (invoked by Firefox/Chromium via symlink
     * `rosie-native-bridge` or `rosie bridge-stdio` — skips GTK/Vulkan/Gemma init!). */
    if (argc > 0 && argv[0]) {
        const char *base = strrchr(argv[0], '/');
        base = base ? (base + 1) : argv[0];
        if (strcmp(base, "rosie-native-bridge") == 0) {
            return rosie_cu_bridge_run_stdio_proxy(ROSIE_CU_BRIDGE_DEFAULT_PORT);
        }
    }
    if (argc > 1 && strcmp(argv[1], "bridge-stdio") == 0) {
        return rosie_cu_bridge_run_stdio_proxy(ROSIE_CU_BRIDGE_DEFAULT_PORT);
    }

    /* Unified argv parser:
     *  - Global options are accepted anywhere (before OR after the subcommand) in both
     *    `--config /path` and `--config=/path` forms, and are never leaked into goals/queries.
     *  - The subcommand is the first non-option token (so `rosie --config x.toml doctor` works).
     *  - All other tokens — including hyphenated ones like `-s`, `--stat`, `-5` — are preserved
     *    verbatim, in order, as positional arguments for the subcommand.
     *  - `--` ends option parsing; everything after it is positional verbatim. */
    const char *subcmd   = NULL;
    const char *cfg_path = NULL;
    const char *pos_ovr  = NULL;
    const char *pal_ovr  = NULL;
    const char *rest[ROSIE_MAX_CLI_ARGS];
    int n_rest = 0;
    bool opts_done = false;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!a) continue;
        if (!opts_done) {
            if (strcmp(a, "--") == 0) { opts_done = true; continue; }
            const char *ival = NULL;
            const char **slot = NULL;
            const char *oname = NULL;
            if (match_long_opt(a, "--config", &ival))        { slot = &cfg_path; oname = "--config"; }
            else if (match_long_opt(a, "--position", &ival)) { slot = &pos_ovr;  oname = "--position"; }
            else if (match_long_opt(a, "--palette", &ival))  { slot = &pal_ovr;  oname = "--palette"; }
            if (slot) {
                if (!ival) {
                    if (i + 1 >= argc || !argv[i + 1]) {
                        fprintf(stderr, "rosie: option '%s' requires a value\n", oname);
                        return 2;
                    }
                    ival = argv[++i];
                }
                if (!*ival) {
                    fprintf(stderr, "rosie: option '%s' requires a non-empty value\n", oname);
                    return 2;
                }
                *slot = ival;
                continue;
            }
            /* Help only before the subcommand or as its first argument (never inside free text). */
            if ((strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) && (!subcmd || n_rest == 0)) {
                print_help();
                return 0;
            }
            if (!subcmd && a[0] == '-') {
                fprintf(stderr, "rosie: unknown option '%s'\n\n", a);
                print_help();
                return 1;
            }
        }
        if (!subcmd) {
            subcmd = a;
        } else if (n_rest < ROSIE_MAX_CLI_ARGS) {
            rest[n_rest++] = a;
        }
    }
    if (!subcmd) subcmd = "daemon";

    const char *extra1 = n_rest > 0 ? rest[0] : NULL;
    const char *extra2 = n_rest > 1 ? rest[1] : NULL;
    const char *extra3 = n_rest > 2 ? rest[2] : NULL;

    if (strcmp(subcmd, "daemon") == 0 || strcmp(subcmd, "preview") == 0) {
        VoxHudOptions opts = {
            .config_path       = cfg_path,
            .position_override = pos_ovr,
            .palette_override  = pal_ovr,
            .preview_mode      = (strcmp(subcmd, "preview") == 0),
        };
        return vox_hud_run(&opts);
    }
    if (strcmp(subcmd, "postprocess") == 0) return vox_cmd_postprocess(cfg_path);
    if (strcmp(subcmd, "edit") == 0)        return vox_cmd_edit(cfg_path, extra1);
    if (strcmp(subcmd, "translate") == 0)   return vox_cmd_translate(cfg_path, extra1);
    if (strcmp(subcmd, "meeting") == 0) {
        /* Support unquoted multi-word text (`note`, `ask`, `search`), `--template <name>` on
         * `transcribe`, and 3-arg `rename-speaker <id> <old> <new>` cleanly! */
        const char *m_act = NULL;
        const char *m_a1  = NULL;
        const char *m_a2  = NULL;
        const char *m_a3  = NULL;
        const char *m_tpl = NULL;
        const char *m_fmt = NULL;
        bool        m_all = false;
        const char *m_pos[ROSIE_MAX_CLI_ARGS];
        int n_mpos = 0;

        for (int i = 0; i < n_rest; i++) {
            const char *a = rest[i];
            const char *ival = NULL;
            if (match_long_opt(a, "--template", &ival) || strcmp(a, "-t") == 0) {
                if (!ival && i + 1 < n_rest) ival = rest[++i];
                if (ival && *ival) m_tpl = ival;
                continue;
            }
            if (match_long_opt(a, "--format", &ival) || strcmp(a, "-f") == 0) {
                if (!ival && i + 1 < n_rest) ival = rest[++i];
                if (ival && *ival) m_fmt = ival;
                continue;
            }
            if (strcmp(a, "--all") == 0) {
                m_all = true;
                continue;
            }
            m_pos[n_mpos++] = a;
        }
        if (n_mpos > 0) m_act = m_pos[0];
        if (n_mpos > 1) m_a1  = m_pos[1];
        if (n_mpos > 2) m_a2  = m_pos[2];
        if (n_mpos > 3) m_a3  = m_pos[3];
        char joined[1024];
        char joined_rest[1024];
        join_args(m_pos, 1, n_mpos, joined, sizeof(joined));
        join_args(m_pos, 2, n_mpos, joined_rest, sizeof(joined_rest));

        if (m_act && strcmp(m_act, "ask") == 0) {
            return vox_cmd_meeting(cfg_path, m_act, m_a1, joined_rest[0] ? joined_rest : NULL, NULL);
        }
        if (m_act && (strcmp(m_act, "note") == 0 || strcmp(m_act, "search") == 0)) {
            return vox_cmd_meeting(cfg_path, m_act, joined[0] ? joined : m_a1, NULL, NULL);
        }
        if (m_act && strcmp(m_act, "transcribe") == 0) {
            return vox_cmd_meeting(cfg_path, m_act, m_a1, m_tpl ? m_tpl : m_a2, NULL);
        }
        if (m_act && strcmp(m_act, "export") == 0) {
            return vox_cmd_meeting(cfg_path, m_act, m_a1, m_fmt ? m_fmt : m_a2, NULL);
        }
        if (m_act && strcmp(m_act, "tasks") == 0 && m_all && !m_a1) {
            return vox_cmd_meeting(cfg_path, m_act, "all", NULL, NULL);
        }
        return vox_cmd_meeting(cfg_path, m_act, m_a1, m_a2, m_a3);
    }
    if (strcmp(subcmd, "agent") == 0 || strcmp(subcmd, "chat") == 0 ||
        strcmp(subcmd, "skill") == 0 || strcmp(subcmd, "vault") == 0) {
        /* Join multi-word goals/replies/queries cleanly so `rosie agent run git diff --stat` works
         * unquoted, keeping every hyphenated token intact. */
        char joined[512];
        join_args(rest, 1, n_rest, joined, sizeof(joined));
        const char *arg = joined[0] ? joined : extra2;
        if (strcmp(subcmd, "agent") == 0) return vox_cmd_agent(cfg_path, extra1, arg);
        if (strcmp(subcmd, "chat") == 0)  return vox_cmd_chat(cfg_path, extra1, arg);
        if (strcmp(subcmd, "skill") == 0) return vox_cmd_skill(cfg_path, extra1, arg);
        return vox_cmd_vault(extra1, arg);
    }
    if (strcmp(subcmd, "workflow") == 0) {
        /* Collect positional args after `rosie workflow <action>` so unquoted multi-word names,
         * picker intents, and human schedules ("every 30m", "daily 09:00") work naturally! */
        const char *const *pos_args = rest;
        int n_pos = n_rest > 64 ? 64 : n_rest;
        const char *wf_act = (n_pos > 0) ? pos_args[0] : NULL;
        char arg1_buf[512] = "";
        char arg2_buf[256] = "";
        if (wf_act && n_pos > 1) {
            if (strcmp(wf_act, "schedule") == 0) {
                snprintf(arg1_buf, sizeof(arg1_buf), "%s", pos_args[1]);
                join_args(pos_args, 2, n_pos, arg2_buf, sizeof(arg2_buf));
            } else {
                int end_idx = n_pos;
                if (strcmp(wf_act, "new") == 0 && n_pos >= 3) {
                    const char *last = pos_args[n_pos - 1];
                    if (strcmp(last, "browser_background") == 0 || strcmp(last, "native_fg") == 0 ||
                        strcmp(last, "native") == 0 || strcmp(last, "hybrid") == 0) {
                        snprintf(arg2_buf, sizeof(arg2_buf), "%s", last);
                        end_idx = n_pos - 1;
                    }
                }
                join_args(pos_args, 1, end_idx, arg1_buf, sizeof(arg1_buf));
            }
        }
        return vox_cmd_workflow(cfg_path, wf_act,
                                arg1_buf[0] ? arg1_buf : NULL,
                                arg2_buf[0] ? arg2_buf : NULL);
    }
    if (strcmp(subcmd, "speak") == 0)      return vox_cmd_speak(cfg_path, extra1, extra2);
    if (strcmp(subcmd, "identity") == 0) {
        return vox_cmd_identity(extra1, extra2, extra3, n_rest > 3 ? rest[3] : NULL);
    }
    if (strcmp(subcmd, "os") == 0) {
        int n_os = n_rest;
        return vox_cmd_os(n_os > 0 ? rest[0] : NULL,
                          n_os > 1 ? rest[1] : NULL,
                          n_os > 2 ? rest[2] : NULL,
                          n_os > 3 ? &rest[3] : NULL,
                          n_os > 3 ? (size_t)(n_os - 3) : 0u);
    }
    if (strcmp(subcmd, "sys") == 0) {
        bool confirmed = false;
        const char *spos[4] = { NULL, NULL, NULL, NULL };
        int n_spos = 0;
        for (int i = 0; i < n_rest; i++) {
            if (strcmp(rest[i], "--confirm") == 0 || strcmp(rest[i], "-y") == 0) {
                confirmed = true;
                continue;
            }
            if (n_spos < 3) spos[n_spos++] = rest[i];
        }
        return vox_cmd_sys(spos[0], spos[1], spos[2], confirmed);
    }
    if (strcmp(subcmd, "audit") == 0)      return vox_cmd_audit(extra1);
    if (strcmp(subcmd, "pqc") == 0)        return vox_cmd_pqc(extra1);
    if (strcmp(subcmd, "vocab") == 0)       return vox_cmd_vocab(cfg_path, extra1, extra2);
    if (strcmp(subcmd, "snippet") == 0)     return vox_cmd_snippet(cfg_path, extra1, extra2, extra3);
    if (strcmp(subcmd, "pause") == 0)       return vox_cmd_pause(cfg_path, extra1);
    if (strcmp(subcmd, "paste-last") == 0)  return vox_cmd_paste_last(cfg_path);
    if (strcmp(subcmd, "post-output") == 0) return vox_cmd_post_output();
    if (strcmp(subcmd, "notice") == 0)      return vox_cmd_notice(extra1, extra2, NULL);
    if (strcmp(subcmd, "lang") == 0)        return vox_cmd_lang(cfg_path, extra1);
    if (strcmp(subcmd, "history") == 0)     return vox_cmd_history(cfg_path, extra1, extra2);
    if (strcmp(subcmd, "menu") == 0 || strcmp(subcmd, "hub") == 0) {
        return vox_cmd_settings_ex(cfg_path, false);
    }
    if (strcmp(subcmd, "settings") == 0) {
        bool direct = false;
        for (int i = 0; i < n_rest; i++) {
            if (rest[i] && strcmp(rest[i], "--direct") == 0) {
                direct = true;
                break;
            }
        }
        return vox_cmd_settings_ex(cfg_path, direct);
    }
    if (strcmp(subcmd, "mascot-lab") == 0)  return vox_mascot_lab_run(cfg_path);
    if (strcmp(subcmd, "cu-radar") == 0)    return rosie_cu_radar_run_cli(extra1, extra2);
    if (strcmp(subcmd, "wake") == 0)        return vox_cmd_wake(cfg_path, extra1, extra2);
    if (strcmp(subcmd, "pair") == 0)        return vox_cmd_pair(cfg_path, extra1, extra2);
    if (strcmp(subcmd, "models") == 0)      return vox_cmd_models(cfg_path, extra1);
    if (strcmp(subcmd, "doctor") == 0)      return vox_cmd_doctor(cfg_path);
    if (strcmp(subcmd, "init") == 0)        return vox_cmd_init(cfg_path);

    fprintf(stderr, "Unknown subcommand: %s\n", subcmd);
    print_help();
    return 1;
}
