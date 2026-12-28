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
        "  settings                Open the 144 Hz visual Quick-Settings HUD (arrow keys)\n"
        "  skill [list|show|toggle|rm|dir|save|refine]  Manage Semantic Markdown voice skills\n"
        "  workflow [list|show|new|run|dry-run|resume|stop|pick-web|pick-native|schedule|status|rm]\n"
        "                          Deterministic hybrid browser/desktop workflows & voice studio\n"
        "  identity [list|role <name> <owner|trusted|contact>|prefs <name> <lang> [voice]]\n"
        "                          Manage speaker RBAC roles & personal voice preferences\n"
        "  vault search <query>    Search personal & shared Drop-Vault with hard path-jail authz\n"
        "  os [known-dir|terminal-plan|deeplink]  Cross-platform OS folders, terminals & deep-links\n"
        "  audit [verify]          Verify SHA-256 hash-chained tamper-evident audit log\n"
        "  pqc self-test           Run live FIPS 203 ML-KEM-768, X25519, AES-256-GCM & Argon2id test\n"
        "  wake [status|toggle|on|off|setup]      Manage opt-in local wake-word listener\n"
        "  pair [connect <uri>|rotate]            Show TLS 1.3 server pairing URI/QR or connect client\n"
        "  models [status|remove]                 Inspect or remove local cached GGUF models\n"
        "  doctor                  Check ASR, LLM latency, preview, wake-word, and Wayland tools\n"
        "  init                    Generate ~/.config/rosie/config.toml & print next steps\n\n"
        "Options (daemon / preview / doctor / init / postprocess / pause):\n"
        "  --config <path>         Path to rosie config.toml\n"
        "  --position <pos>        bottom-center | bottom-left | bottom-right |\n"
        "                          top-center | top-left | top-right | center\n"
        "  --palette <name>        rose | gemini | matugen | aurora | sunset | custom\n"
        "  -h, --help              Show this help\n",
        vox_asr_backend()->name,
        vox_llm_backend()->name,
        vox_audio_backend()->name,
        vox_preview_backend()->name,
        vox_wake_backend()->name
    );
}

int main(int argc, char **argv) {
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

    const char *subcmd   = "daemon";
    const char *cfg_path = NULL;
    const char *pos_ovr  = NULL;
    const char *pal_ovr  = NULL;
    const char *extra1   = NULL;
    const char *extra2   = NULL;
    const char *extra3   = NULL;
    int arg_start        = 1;

    if (argc > 1 && argv[1][0] != '-') {
        subcmd = argv[1];
        arg_start = 2;
    }

    for (int i = arg_start; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_help();
            return 0;
        } else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            cfg_path = argv[++i];
        } else if (strcmp(argv[i], "--position") == 0 && i + 1 < argc) {
            pos_ovr = argv[++i];
        } else if (strcmp(argv[i], "--palette") == 0 && i + 1 < argc) {
            pal_ovr = argv[++i];
        } else if (!extra1) {
            extra1 = argv[i];
        } else if (!extra2) {
            extra2 = argv[i];
        } else if (!extra3) {
            extra3 = argv[i];
        }
    }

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
        char joined[1024] = "";
        size_t jpos = 0u;
        char joined_rest[1024] = "";
        size_t rpos = 0u;
        int pos_idx = 0;

        for (int i = arg_start; i < argc; i++) {
            if (strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "--position") == 0 ||
                strcmp(argv[i], "--palette") == 0) {
                i++;
                continue;
            }
            if ((strcmp(argv[i], "--template") == 0 || strcmp(argv[i], "-t") == 0) && i + 1 < argc) {
                m_tpl = argv[++i];
                continue;
            }
            if ((strcmp(argv[i], "--format") == 0 || strcmp(argv[i], "-f") == 0) && i + 1 < argc) {
                m_fmt = argv[++i];
                continue;
            }
            if (strcmp(argv[i], "--all") == 0) {
                m_all = true;
                continue;
            }
            if (argv[i][0] == '-') continue;
            if (pos_idx == 0) {
                m_act = argv[i];
            } else {
                if (pos_idx == 1)      m_a1 = argv[i];
                else if (pos_idx == 2) m_a2 = argv[i];
                else if (pos_idx == 3) m_a3 = argv[i];
                if (jpos > 0u && jpos + 1u < sizeof(joined)) joined[jpos++] = ' ';
                size_t alen = strlen(argv[i]);
                if (jpos + alen >= sizeof(joined)) alen = sizeof(joined) - 1u - jpos;
                memcpy(joined + jpos, argv[i], alen);
                jpos += alen;
                joined[jpos] = '\0';
                if (pos_idx >= 2) {
                    if (rpos > 0u && rpos + 1u < sizeof(joined_rest)) joined_rest[rpos++] = ' ';
                    size_t rlen = strlen(argv[i]);
                    if (rpos + rlen >= sizeof(joined_rest)) rlen = sizeof(joined_rest) - 1u - rpos;
                    memcpy(joined_rest + rpos, argv[i], rlen);
                    rpos += rlen;
                    joined_rest[rpos] = '\0';
                }
            }
            pos_idx++;
        }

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
    if (strcmp(subcmd, "agent") == 0) {
        /* Join multi-word goals/replies cleanly so `rosie agent run check git status` works unquoted! */
        char joined[512] = "";
        size_t pos = 0;
        for (int i = arg_start + 1; i < argc; i++) {
            if (strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "--position") == 0 || strcmp(argv[i], "--palette") == 0) {
                i++;
                continue;
            }
            if (argv[i][0] == '-') continue;
            if (pos > 0 && pos + 1 < sizeof(joined)) joined[pos++] = ' ';
            size_t alen = strlen(argv[i]);
            if (pos + alen >= sizeof(joined)) alen = sizeof(joined) - 1 - pos;
            memcpy(joined + pos, argv[i], alen);
            pos += alen;
            joined[pos] = '\0';
        }
        return vox_cmd_agent(cfg_path, extra1, joined[0] ? joined : extra2);
    }
    if (strcmp(subcmd, "chat") == 0) {
        char joined[512] = "";
        size_t pos = 0;
        for (int i = arg_start + 1; i < argc; i++) {
            if (strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "--position") == 0 || strcmp(argv[i], "--palette") == 0) {
                i++;
                continue;
            }
            if (argv[i][0] == '-') continue;
            if (pos > 0 && pos + 1 < sizeof(joined)) joined[pos++] = ' ';
            size_t alen = strlen(argv[i]);
            if (pos + alen >= sizeof(joined)) alen = sizeof(joined) - 1 - pos;
            memcpy(joined + pos, argv[i], alen);
            pos += alen;
            joined[pos] = '\0';
        }
        return vox_cmd_chat(cfg_path, extra1, joined[0] ? joined : extra2);
    }
    if (strcmp(subcmd, "skill") == 0) {
        char joined[512] = "";
        size_t pos = 0;
        for (int i = arg_start + 1; i < argc; i++) {
            if (strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "--position") == 0 || strcmp(argv[i], "--palette") == 0) {
                i++;
                continue;
            }
            if (argv[i][0] == '-') continue;
            if (pos > 0 && pos + 1 < sizeof(joined)) joined[pos++] = ' ';
            size_t alen = strlen(argv[i]);
            if (pos + alen >= sizeof(joined)) alen = sizeof(joined) - 1 - pos;
            memcpy(joined + pos, argv[i], alen);
            pos += alen;
            joined[pos] = '\0';
        }
        return vox_cmd_skill(cfg_path, extra1, joined[0] ? joined : extra2);
    }
    if (strcmp(subcmd, "workflow") == 0) {
        /* Collect positional args after `rosie workflow <action>` so unquoted multi-word names,
         * picker intents, and human schedules ("every 30m", "daily 09:00") work naturally! */
        const char *pos_args[64];
        int n_pos = 0;
        for (int i = arg_start; i < argc && n_pos < 64; i++) {
            if (strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "--position") == 0 ||
                strcmp(argv[i], "--palette") == 0) {
                i++;
                continue;
            }
            if (argv[i][0] == '-') continue;
            pos_args[n_pos++] = argv[i];
        }
        const char *wf_act = (n_pos > 0) ? pos_args[0] : NULL;
        char arg1_buf[512] = "";
        char arg2_buf[256] = "";
        if (wf_act && n_pos > 1) {
            if (strcmp(wf_act, "schedule") == 0) {
                snprintf(arg1_buf, sizeof(arg1_buf), "%s", pos_args[1]);
                size_t p = 0;
                for (int i = 2; i < n_pos; i++) {
                    if (p > 0 && p + 1 < sizeof(arg2_buf)) arg2_buf[p++] = ' ';
                    size_t l = strlen(pos_args[i]);
                    if (p + l >= sizeof(arg2_buf)) l = sizeof(arg2_buf) - 1 - p;
                    memcpy(arg2_buf + p, pos_args[i], l);
                    p += l;
                    arg2_buf[p] = '\0';
                }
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
                size_t p = 0;
                for (int i = 1; i < end_idx; i++) {
                    if (p > 0 && p + 1 < sizeof(arg1_buf)) arg1_buf[p++] = ' ';
                    size_t l = strlen(pos_args[i]);
                    if (p + l >= sizeof(arg1_buf)) l = sizeof(arg1_buf) - 1 - p;
                    memcpy(arg1_buf + p, pos_args[i], l);
                    p += l;
                    arg1_buf[p] = '\0';
                }
            }
        }
        return vox_cmd_workflow(cfg_path, wf_act,
                                arg1_buf[0] ? arg1_buf : NULL,
                                arg2_buf[0] ? arg2_buf : NULL);
    }
    if (strcmp(subcmd, "speak") == 0)      return vox_cmd_speak(cfg_path, extra1, extra2);
    if (strcmp(subcmd, "identity") == 0) {
        const char *id_args[4] = {NULL, NULL, NULL, NULL};
        int n_id = 0;
        for (int i = arg_start; i < argc && n_id < 4; i++) {
            if (strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "--position") == 0 ||
                strcmp(argv[i], "--palette") == 0) {
                i++;
                continue;
            }
            if (argv[i][0] == '-') continue;
            id_args[n_id++] = argv[i];
        }
        return vox_cmd_identity(id_args[0], id_args[1], id_args[2], id_args[3]);
    }
    if (strcmp(subcmd, "vault") == 0) {
        char joined[512] = "";
        size_t pos = 0;
        for (int i = arg_start + 1; i < argc; i++) {
            if (strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "--position") == 0 ||
                strcmp(argv[i], "--palette") == 0) {
                i++;
                continue;
            }
            if (argv[i][0] == '-') continue;
            if (pos > 0 && pos + 1 < sizeof(joined)) joined[pos++] = ' ';
            size_t alen = strlen(argv[i]);
            if (pos + alen >= sizeof(joined)) alen = sizeof(joined) - 1 - pos;
            memcpy(joined + pos, argv[i], alen);
            pos += alen;
            joined[pos] = '\0';
        }
        return vox_cmd_vault(extra1, joined[0] ? joined : extra2);
    }
    if (strcmp(subcmd, "os") == 0) {
        const char *os_pos[16];
        int n_os = 0;
        for (int i = arg_start; i < argc && n_os < 16; i++) {
            if (strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "--position") == 0 ||
                strcmp(argv[i], "--palette") == 0) {
                i++;
                continue;
            }
            if (argv[i][0] == '-' && n_os < 3) continue;
            os_pos[n_os++] = argv[i];
        }
        return vox_cmd_os(n_os > 0 ? os_pos[0] : NULL,
                          n_os > 1 ? os_pos[1] : NULL,
                          n_os > 2 ? os_pos[2] : NULL,
                          n_os > 3 ? &os_pos[3] : NULL,
                          n_os > 3 ? (size_t)(n_os - 3) : 0u);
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
    if (strcmp(subcmd, "settings") == 0)    return vox_cmd_settings(cfg_path);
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
