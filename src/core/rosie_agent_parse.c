/* Pure C17 Hybrid OS Agent — Stateless 3-Tier Safety Classifier & Action Parser.
 *
 * Extracted from `rosie_agent.c` for clean Single Responsibility & zero hidden state.
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies.
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_agent.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- Strict 3-Tier Safety Classifier ---------- */

bool rosie_agent_is_readonly_shell(const char *cmd) {
    if (!cmd) return false;
    while (*cmd && isspace((unsigned char)*cmd)) cmd++;
    if (!*cmd) return false;

    /* Reject ANY shell metacharacters, pipes, chaining, redirection, or subshells in auto-tier! */
    for (const char *p = cmd; *p; p++) {
        if (*p == '|' || *p == ';' || *p == '&' || *p == '>' || *p == '<' ||
            *p == '`' || *p == '$' || *p == '\n' || *p == '\r') {
            return false;
        }
    }

    static const char *const k_safe_prefixes[] = {
        "ls", "pwd", "whoami", "date", "uname", "uptime", "free", "df",
        "cat ", "head ", "tail ", "wc ", "stat ", "file ", "which ",
        "grep ", "rg ", "find ", "ps", "ss ", "ip ", "echo ",
        "git status", "git diff", "git log", "git branch", "git rev-parse",
        "git -C ",
        "systemctl --user status", "systemctl --user is-active",
        "hyprctl clients", "hyprctl activewindow", "hyprctl workspaces",
        "curl -s http://localhost", "curl -s http://127.0.0.1",
        "curl -sI http://localhost", "curl -sI http://127.0.0.1",
    };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(k_safe_prefixes); i++) {
        size_t len = strlen(k_safe_prefixes[i]);
        if (strncmp(cmd, k_safe_prefixes[i], len) == 0) {
            /* For `git -C <path> <subcmd>`, verify the subcommand is strictly read-only! */
            if (strcmp(k_safe_prefixes[i], "git -C ") == 0) {
                const char *rest = cmd + len;
                while (*rest && isspace((unsigned char)*rest)) rest++;
                while (*rest && !isspace((unsigned char)*rest)) rest++;
                while (*rest && isspace((unsigned char)*rest)) rest++;
                return strncmp(rest, "status", 6) == 0 || strncmp(rest, "diff", 4) == 0 ||
                       strncmp(rest, "log", 3) == 0 || strncmp(rest, "branch", 6) == 0 ||
                       strncmp(rest, "rev-parse", 9) == 0;
            }
            /* Ensure exact token match for bare commands like "ls" or "ps" */
            if (k_safe_prefixes[i][len - 1] == ' ' || cmd[len] == '\0' || isspace((unsigned char)cmd[len])) {
                return true;
            }
        }
    }
    return false;
}

bool rosie_agent_is_destructive_shell(const char *cmd) {
    if (!cmd) return true;
    char low[512];
    size_t n = strlen(cmd);
    if (n >= sizeof(low)) n = sizeof(low) - 1;
    for (size_t i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)cmd[i]);
    low[n] = '\0';

    static const char *const k_danger[] = {
        "rm ", "rm\t", "rmdir ", "unlink ", "shred ", "wipe ", "dd ", "mkfs", "fdisk",
        "parted", "chmod ", "chown ", "killall ", "pkill ", "shutdown", "reboot", "poweroff",
        "git push", "git reset --hard", "git clean -f", "pacman -r", "apt remove", "apt purge",
        "dnf remove", "systemctl disable", "systemctl stop", "drop table", "truncate ",
        "> /", ">/etc", ">/dev", "curl -x post", "curl -x delete", "curl --data",
    };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(k_danger); i++) {
        if (strstr(low, k_danger[i]) != NULL) return true;
    }
    return false;
}

static bool label_has_destructive_verb(const char *s) {
    if (!s || !*s) return false;
    char low[256];
    size_t n = strlen(s);
    if (n >= sizeof(low)) n = sizeof(low) - 1;
    for (size_t i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)s[i]);
    low[n] = '\0';

    static const char *const k_risky[] = {
        "delete", "remove", "erase", "wipe", "format", "uninstall", "destroy",
        "purchase", "buy now", "checkout", "pay ", "transfer", "wire ",
        "shutdown", "power off", "reboot", "force push", "drop table",
        "sil", "kaldır", "satın al", "öde", "kapat"
    };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(k_risky); i++) {
        if (strstr(low, k_risky[i]) != NULL) return true;
    }
    return false;
}

/* ---------- JSON escape decoding + tool-name normalization (anti-bypass) ---------- */

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool parse_hex4(const char *p, uint32_t *out_val) {
    uint32_t v = 0u;
    for (int i = 0; i < 4; i++) {
        int nib = hex_nibble(p[i]);
        if (nib < 0) return false;
        v = (v << 4) | (uint32_t)nib;
    }
    *out_val = v;
    return true;
}

/* Decode one `\uXXXX` (+ optional low surrogate) at `p` (pointing at 'u'); returns chars consumed
 * after the backslash (0 on failure) and writes the code point. */
static size_t decode_u_escape(const char *p, uint32_t *cp_out) {
    uint32_t cp = 0u;
    if (p[0] != 'u' || !parse_hex4(p + 1, &cp)) return 0u;
    size_t used = 5u;
    if (cp >= 0xD800u && cp <= 0xDBFFu && p[5] == '\\' && p[6] == 'u') {
        uint32_t lo = 0u;
        if (parse_hex4(p + 7, &lo) && lo >= 0xDC00u && lo <= 0xDFFFu) {
            cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
            used = 11u;
        }
    }
    *cp_out = cp;
    return used;
}

/* Decode JSON string escapes (incl. \uXXXX) of raw text `src` into UTF-8 `out`. */
static void decode_json_escapes(const char *src, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!src) return;
    size_t n = 0u;
    const char *p = src;
    while (*p && n + 1u < cap) {
        if (*p == '\\' && p[1]) {
            p++;
            uint32_t cp = 0u;
            size_t used = decode_u_escape(p, &cp);
            if (used > 0u) {
                p += used;
                char u8[4];
                size_t ulen = (cp == 0u) ? 0u : rosie_utf8_encode(cp, u8);
                if (ulen > 0u && n + ulen < cap) {
                    memcpy(out + n, u8, ulen);
                    n += ulen;
                }
                continue;
            }
            char ch = *p++;
            if (ch == 'n') ch = '\n';
            else if (ch == 'r') ch = '\r';
            else if (ch == 't') ch = '\t';
            else if (ch == 'b') ch = '\b';
            else if (ch == 'f') ch = '\f';
            out[n++] = ch;
        } else {
            out[n++] = *p++;
        }
    }
    out[n] = '\0';
}

/* Normalize `provider.tool` (and escaped variants) -> lowercase bare tool (e.g. `pty.pty_run` ->
 * `pty_run`) plus lowercase provider prefix (`pty`). */
static void normalize_tool_name(const char *raw, char *bare_out, size_t bare_cap,
                                char *prov_out, size_t prov_cap) {
    if (bare_out && bare_cap > 0u) bare_out[0] = '\0';
    if (prov_out && prov_cap > 0u) prov_out[0] = '\0';
    if (!raw || !*raw) return;
    char dec[160];
    decode_json_escapes(raw, dec, sizeof(dec));
    char *t = rosie_str_trim_inplace(dec);
    for (char *q = t; *q; q++) *q = (char)tolower((unsigned char)*q);
    /* Accept `/`, `:` and `.` provider separators alike (`pty/pty_run`, `pty::pty_run`). */
    char *sep = NULL;
    for (char *q = t; *q; q++) {
        if (*q == '.' || *q == '/' || *q == ':') sep = q;
    }
    if (sep && sep[1] != '\0') {
        if (prov_out && prov_cap > 0u) {
            char *ps = t;
            size_t plen = (size_t)(sep - ps);
            while (plen > 0u && (ps[plen - 1u] == ':' || ps[plen - 1u] == '.')) plen--;
            if (plen >= prov_cap) plen = prov_cap - 1u;
            memcpy(prov_out, ps, plen);
            prov_out[plen] = '\0';
        }
        if (bare_out && bare_cap > 0u) rosie_strlcpy(bare_out, sep + 1, bare_cap);
    } else if (bare_out && bare_cap > 0u) {
        rosie_strlcpy(bare_out, t, bare_cap);
    }
}

/* Detect privilege escalation (`sudo`, `doas`, `pkexec`, `su`, `runas`) at any command boundary
 * (start, after `;`/`|`/`&`/`$(`/backtick, or wrapped by env/xargs), with JSON escapes decoded. */
static bool has_priv_esc_cmd(const char *cmd) {
    if (!cmd || !*cmd) return false;
    char dec[600];
    decode_json_escapes(cmd, dec, sizeof(dec));
    for (char *q = dec; *q; q++) *q = (char)tolower((unsigned char)*q);
    static const char *const k_priv[] = { "sudo", "doas", "pkexec", "su", "runas" };
    const char *p = dec;
    while (*p) {
        while (*p && (isspace((unsigned char)*p) || *p == ';' || *p == '|' || *p == '&' ||
                      *p == '(' || *p == '`' || *p == '"' || *p == '\'' || *p == '{')) {
            p++;
        }
        if (!*p) break;
        const char *ts = p;
        while (*p && !isspace((unsigned char)*p) && *p != ';' && *p != '|' && *p != '&' &&
               *p != '(' && *p != ')' && *p != '`' && *p != '"' && *p != '\'') {
            p++;
        }
        const char *base = ts;
        for (const char *q = ts; q < p; q++) {
            if (*q == '/' || *q == '\\') base = q + 1;
        }
        size_t blen = (size_t)(p - base);
        if (blen > 4u && memcmp(base + blen - 4u, ".exe", 4) == 0) blen -= 4u;
        for (size_t k = 0u; k < ROSIE_ARRAY_LEN(k_priv); k++) {
            size_t klen = strlen(k_priv[k]);
            if (blen == klen && memcmp(base, k_priv[k], klen) == 0) return true;
        }
        /* Wrapper commands: inspect their next token as a command too. */
        if ((blen == 3u && memcmp(base, "env", 3) == 0) ||
            (blen == 5u && memcmp(base, "xargs", 5) == 0) ||
            (blen == 4u && memcmp(base, "exec", 4) == 0) ||
            (blen == 4u && memcmp(base, "nice", 4) == 0) ||
            (blen == 7u && memcmp(base, "command", 7) == 0) ||
            (blen == 7u && memcmp(base, "timeout", 7) == 0)) {
            continue;
        }
        /* Skip argument tokens until the next command boundary. */
        while (*p && *p != ';' && *p != '|' && *p != '&' && *p != '\n' && *p != '\r' &&
               *p != '`' && !(*p == '$' && p[1] == '(')) {
            p++;
        }
        if (*p == '$' && p[1] == '(') p += 2;
    }
    return false;
}

static bool is_catastrophic_shell(const char *cmd) {
    if (!cmd || !*cmd) return false;
    char dec[600];
    decode_json_escapes(cmd, dec, sizeof(dec));
    for (char *q = dec; *q; q++) *q = (char)tolower((unsigned char)*q);
    if (strstr(dec, ":(){") || strstr(dec, "rm -rf /") || strstr(dec, "rm -fr /") ||
        strstr(dec, "--no-preserve-root") || strstr(dec, "mkfs") || strstr(dec, "of=/dev/")) {
        return true;
    }
    if ((strstr(dec, "curl") || strstr(dec, "wget")) &&
        (strstr(dec, "|sh") || strstr(dec, "| sh") || strstr(dec, "|bash") || strstr(dec, "| bash") ||
         strstr(dec, "|zsh") || strstr(dec, "| zsh") || strstr(dec, "|iex") || strstr(dec, "| iex") ||
         strstr(dec, "invoke-expression"))) {
        return true;
    }
    return false;
}

static bool extract_json_str(const char *s, const char *key, char *out, size_t cap);

static RosieSafetyTier gate_bank1_payload(const RosieCuMemory *mem, const char *app,
                                          const char *payload, char *reason_out, size_t reason_cap) {
    if (!mem || !payload || !*payload) return ROSIE_TIER_1_AUTO;
    const char *why_ptr = NULL;
    RosieGateVerdict gv = rosie_cu_mem_check_gate(mem, 0u, app, payload, &why_ptr);
    if (gv == ROSIE_GATE_BLOCKED) {
        if (reason_out && reason_cap > 0) {
            snprintf(reason_out, reason_cap, "Bank-1 Hard Block: %s",
                     (why_ptr && *why_ptr) ? why_ptr : "forbidden payload");
        }
        return ROSIE_TIER_3_BLOCKED;
    }
    if (gv == ROSIE_GATE_REQUIRE_CONFIRM) {
        if (reason_out && reason_cap > 0) {
            snprintf(reason_out, reason_cap, "%s: %.120s",
                     (why_ptr && *why_ptr) ? why_ptr : "Confirm action", payload);
        }
        return ROSIE_TIER_2_CONFIRM;
    }
    return ROSIE_TIER_1_AUTO;
}

RosieSafetyTier rosie_agent_classify_safety(const RosieCuMemory *mem,
                                            const RosieAgentAction *act,
                                            const RosieSceneGraph *scene,
                                            char *reason_out, size_t reason_cap) {
    if (!act) return ROSIE_TIER_3_BLOCKED;
    if (reason_out && reason_cap > 0) reason_out[0] = '\0';
    const char *app = (scene && scene->app_id[0]) ? scene->app_id : "";

    /* Decode TOOL payloads (normalize `provider.tool`, unwrap JSON \uXXXX escapes & cmd/input). */
    char tool_bare[96] = "";
    char tool_prov[48] = "";
    char tool_decoded[600] = "";
    char tool_cmd[512] = "";
    bool is_exec_tool = false;
    if (act->kind == ROSIE_AG_TOOL) {
        normalize_tool_name(act->arg1, tool_bare, sizeof(tool_bare), tool_prov, sizeof(tool_prov));
        decode_json_escapes(act->arg2, tool_decoded, sizeof(tool_decoded));
        if (!extract_json_str(act->arg2, "cmd", tool_cmd, sizeof(tool_cmd)) &&
            !extract_json_str(act->arg2, "command", tool_cmd, sizeof(tool_cmd)) &&
            !extract_json_str(act->arg2, "input", tool_cmd, sizeof(tool_cmd)) &&
            !extract_json_str(act->arg2, "script", tool_cmd, sizeof(tool_cmd))) {
            rosie_strlcpy(tool_cmd, tool_decoded, sizeof(tool_cmd));
        }
        bool prov_exec = (strcmp(tool_prov, "pty") == 0 || strcmp(tool_prov, "shell") == 0 ||
                          strcmp(tool_prov, "schedule") == 0 || strcmp(tool_prov, "terminal") == 0);
        bool name_exec = (strcmp(tool_bare, "pty_run") == 0 || strcmp(tool_bare, "pty_send") == 0 ||
                          strstr(tool_bare, "shell") != NULL || strstr(tool_bare, "exec") != NULL ||
                          strstr(tool_bare, "run_command") != NULL || strstr(tool_bare, "schedule") != NULL);
        is_exec_tool = (prov_exec || name_exec) && strcmp(tool_bare, "pty_read") != 0;
    }

    /* Unconditional Tier-3 Hard Block on privilege escalation / catastrophic payloads across
     * SHELL, SCHEDULE and TOOL (independent of whether Bank-1 memory is attached). */
    if (act->kind == ROSIE_AG_SHELL && has_priv_esc_cmd(act->arg1)) {
        if (reason_out && reason_cap > 0) {
            snprintf(reason_out, reason_cap, "Bank-1 Hard Block: privilege escalation disallowed");
        }
        return ROSIE_TIER_3_BLOCKED;
    }
    if (act->kind == ROSIE_AG_SCHEDULE &&
        (has_priv_esc_cmd(act->arg2) || has_priv_esc_cmd(act->arg1) || is_catastrophic_shell(act->arg2))) {
        if (reason_out && reason_cap > 0) {
            snprintf(reason_out, reason_cap, "Bank-1 Hard Block: forbidden scheduled command");
        }
        return ROSIE_TIER_3_BLOCKED;
    }
    if (act->kind == ROSIE_AG_TOOL &&
        (has_priv_esc_cmd(tool_cmd) || is_catastrophic_shell(tool_cmd) ||
         is_catastrophic_shell(tool_decoded))) {
        if (reason_out && reason_cap > 0) {
            snprintf(reason_out, reason_cap, "Bank-1 Hard Block: forbidden tool command");
        }
        return ROSIE_TIER_3_BLOCKED;
    }

    /* Tier 3 Hard Block: Bank-1 canonicalizer (blocks rm -rf, curl|sh, dd, exfil, etc.)
     * enforced across SHELL, OPEN_APP, TYPE, SCHEDULE and TOOL. */
    if (mem) {
        RosieSafetyTier t = ROSIE_TIER_1_AUTO;
        if (act->kind == ROSIE_AG_SHELL || act->kind == ROSIE_AG_OPEN_APP || act->kind == ROSIE_AG_TYPE) {
            t = gate_bank1_payload(mem, app, act->arg1[0] ? act->arg1 : act->arg2, reason_out, reason_cap);
        } else if (act->kind == ROSIE_AG_SCHEDULE) {
            t = gate_bank1_payload(mem, app, act->arg2, reason_out, reason_cap);
            if (t == ROSIE_TIER_1_AUTO) t = gate_bank1_payload(mem, app, act->arg1, reason_out, reason_cap);
        } else if (act->kind == ROSIE_AG_TOOL) {
            t = gate_bank1_payload(mem, app, tool_cmd, reason_out, reason_cap);
            if (t == ROSIE_TIER_1_AUTO) t = gate_bank1_payload(mem, app, tool_decoded, reason_out, reason_cap);
        }
        if (t != ROSIE_TIER_1_AUTO) return t;
    }

    /* Tier 2 Confirm (Autonomous-First Policy — NEVER nag on harmless browser/app/dev commands!):
     * Only pause for genuinely destructive, irreversible, financial, or external-publish actions! */
    if (act->kind == ROSIE_AG_SHELL) {
        if (!rosie_agent_is_readonly_shell(act->arg1) && rosie_agent_is_destructive_shell(act->arg1)) {
            if (reason_out && reason_cap > 0) {
                snprintf(reason_out, reason_cap, "Confirm destructive shell: %.120s", act->arg1);
            }
            return ROSIE_TIER_2_CONFIRM;
        }
        return ROSIE_TIER_1_AUTO;
    }

    if (act->kind == ROSIE_AG_TOOL) {
        /* PTY / shell / schedule tools: anything beyond strict read-only shell needs Tier-2. */
        if (is_exec_tool &&
            (rosie_agent_is_destructive_shell(tool_cmd) || rosie_agent_is_destructive_shell(tool_decoded) ||
             !rosie_agent_is_readonly_shell(tool_cmd))) {
            if (reason_out && reason_cap > 0) {
                snprintf(reason_out, reason_cap, "Confirm exec tool %.40s: %.100s",
                         tool_bare[0] ? tool_bare : "tool", tool_cmd);
            }
            return ROSIE_TIER_2_CONFIRM;
        }
        if (label_has_destructive_verb(tool_bare) || rosie_agent_is_destructive_shell(tool_decoded)) {
            if (reason_out && reason_cap > 0) {
                snprintf(reason_out, reason_cap, "Confirm destructive tool %.60s",
                         tool_bare[0] ? tool_bare : "tool");
            }
            return ROSIE_TIER_2_CONFIRM;
        }
        return ROSIE_TIER_1_AUTO;
    }

    if (act->kind == ROSIE_AG_OPEN_APP) {
        if (label_has_destructive_verb(act->arg1)) {
            if (reason_out && reason_cap > 0) {
                snprintf(reason_out, reason_cap, "Launch sensitive app: %.120s", act->arg1);
            }
            return ROSIE_TIER_2_CONFIRM;
        }
        return ROSIE_TIER_1_AUTO;
    }

    if (act->kind == ROSIE_AG_CLICK_A11Y && scene && act->a11y_id >= 1u && act->a11y_id <= scene->n_nodes) {
        const char *lbl = scene->nodes[act->a11y_id - 1u].label;
        if (label_has_destructive_verb(lbl)) {
            if (reason_out && reason_cap > 0) {
                snprintf(reason_out, reason_cap, "Click sensitive control \"%s\"", lbl);
            }
            return ROSIE_TIER_2_CONFIRM;
        }
    }
    if (act->kind == ROSIE_AG_FIND_CLICK && label_has_destructive_verb(act->arg1)) {
        if (reason_out && reason_cap > 0) {
            snprintf(reason_out, reason_cap, "Click sensitive target \"%s\"", act->arg1);
        }
        return ROSIE_TIER_2_CONFIRM;
    }

    /* SCHEDULE creates persistent unattended execution: ALWAYS Tier-2 (never TIER_1_AUTO). */
    if (act->kind == ROSIE_AG_SCHEDULE) {
        if (reason_out && reason_cap > 0) {
            snprintf(reason_out, reason_cap, "Confirm scheduled command: %.110s",
                     act->arg2[0] ? act->arg2 : act->arg1);
        }
        return ROSIE_TIER_2_CONFIRM;
    }

    return ROSIE_TIER_1_AUTO;
}

/* ---------- Resilient JSON + 1-Line Action Parser ---------- */

static bool extract_json_str(const char *s, const char *key, char *out, size_t cap) {
    if (!s || !key || !out || cap == 0) return false;
    out[0] = '\0';
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == ':' || *p == '\n')) p++;
    if (*p != '"') return false;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < cap) {
        if (*p == '\\' && p[1]) {
            p++;
            uint32_t cp = 0u;
            size_t used = decode_u_escape(p, &cp);
            if (used > 0u) {
                p += used;
                char u8[4];
                size_t ulen = (cp == 0u) ? 0u : rosie_utf8_encode(cp, u8);
                if (ulen > 0u && n + ulen < cap) {
                    memcpy(out + n, u8, ulen);
                    n += ulen;
                }
                continue;
            }
            if (*p == 'n') out[n++] = ' ';
            else if (*p == 't') out[n++] = ' ';
            else out[n++] = *p;
        } else {
            out[n++] = *p;
        }
        p++;
    }
    out[n] = '\0';
    return n > 0;
}

static bool extract_json_int(const char *s, const char *key, int32_t *out) {
    if (!s || !key || !out) return false;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == ':' || *p == '"' || *p == '\'')) p++;
    if (!(*p == '-' || isdigit((unsigned char)*p))) return false;
    *out = (int32_t)strtol(p, NULL, 10);
    return true;
}

static RosieAgentActionKind map_action_name(const char *name) {
    if (!name || !*name) return ROSIE_AG_NONE;
    if (rosie_str_ieq(name, "WORKSPACE") || rosie_str_ieq(name, "SWITCH_WORKSPACE")) return ROSIE_AG_WORKSPACE;
    if (rosie_str_ieq(name, "FOCUS_WIN") || rosie_str_ieq(name, "FOCUS"))  return ROSIE_AG_FOCUS_WIN;
    if (rosie_str_ieq(name, "OPEN_APP")  || rosie_str_ieq(name, "LAUNCH")) return ROSIE_AG_OPEN_APP;
    if (rosie_str_ieq(name, "OPEN_URL")  || rosie_str_ieq(name, "URL"))    return ROSIE_AG_OPEN_URL;
    if (rosie_str_ieq(name, "SWITCH_TAB") || rosie_str_ieq(name, "TAB"))   return ROSIE_AG_SWITCH_TAB;
    if (rosie_str_ieq(name, "NEW_TAB"))   return ROSIE_AG_NEW_TAB;
    if (rosie_str_ieq(name, "CLOSE_TAB")) return ROSIE_AG_CLOSE_TAB;
    if (rosie_str_ieq(name, "CLICK")     || rosie_str_ieq(name, "CLICK_A11Y")) return ROSIE_AG_CLICK_A11Y;
    if (rosie_str_ieq(name, "FIND_CLICK") || rosie_str_ieq(name, "VISION_CLICK")) return ROSIE_AG_FIND_CLICK;
    if (rosie_str_ieq(name, "DOUBLE_CLICK") || rosie_str_ieq(name, "DBLCLICK")) return ROSIE_AG_DOUBLE_CLICK;
    if (rosie_str_ieq(name, "RIGHT_CLICK")  || rosie_str_ieq(name, "RCLICK"))   return ROSIE_AG_RIGHT_CLICK;
    if (rosie_str_ieq(name, "DRAG")         || rosie_str_ieq(name, "MOUSE_DRAG")) return ROSIE_AG_DRAG;
    if (rosie_str_ieq(name, "TYPE"))   return ROSIE_AG_TYPE;
    if (rosie_str_ieq(name, "KEY")     || rosie_str_ieq(name, "PRESS"))  return ROSIE_AG_KEY;
    if (rosie_str_ieq(name, "SCROLL")) return ROSIE_AG_SCROLL;
    if (rosie_str_ieq(name, "SCROLL_AT") || rosie_str_ieq(name, "SCROLL_PANE")) return ROSIE_AG_SCROLL_AT;
    if (rosie_str_ieq(name, "SCROLL_UNTIL")) return ROSIE_AG_SCROLL_UNTIL;
    if (rosie_str_ieq(name, "HOVER_PROBE") || rosie_str_ieq(name, "HOVER")) return ROSIE_AG_HOVER_PROBE;
    if (rosie_str_ieq(name, "READ_SCREEN") || rosie_str_ieq(name, "READ_TERMINAL") ||
        rosie_str_ieq(name, "READ")) return ROSIE_AG_READ_SCREEN;
    if (rosie_str_ieq(name, "LOOK") || rosie_str_ieq(name, "SEE") ||
        rosie_str_ieq(name, "DESCRIBE") || rosie_str_ieq(name, "INSPECT") ||
        rosie_str_ieq(name, "VIEW")) return ROSIE_AG_LOOK;
    if (rosie_str_ieq(name, "REMEMBER") || rosie_str_ieq(name, "MEMORIZE")) return ROSIE_AG_REMEMBER;
    if (rosie_str_ieq(name, "SCHEDULE")) return ROSIE_AG_SCHEDULE;
    if (rosie_str_ieq(name, "SHELL")   || rosie_str_ieq(name, "BASH"))   return ROSIE_AG_SHELL;
    if (rosie_str_ieq(name, "WATCH")   || rosie_str_ieq(name, "WAIT"))   return ROSIE_AG_WATCH;
    if (rosie_str_ieq(name, "NOTIFY")) return ROSIE_AG_NOTIFY;
    if (rosie_str_ieq(name, "ASK")     || rosie_str_ieq(name, "ASK_USER")) return ROSIE_AG_ASK;
    if (rosie_str_ieq(name, "BACKSTEP") || rosie_str_ieq(name, "BACKTRACK") ||
        rosie_str_ieq(name, "UNDO")) return ROSIE_AG_BACKSTEP;
    if (rosie_str_ieq(name, "GO_BACK") || rosie_str_ieq(name, "NAV_BACK") ||
        rosie_str_ieq(name, "BROWSER_BACK") || rosie_str_ieq(name, "BACK")) return ROSIE_AG_GO_BACK;
    if (rosie_str_ieq(name, "WAIT_TEXT") || rosie_str_ieq(name, "WAIT_FOR")) return ROSIE_AG_WAIT_TEXT;
    if (rosie_str_ieq(name, "TOOL") || rosie_str_ieq(name, "BRIDGE_TOOL") ||
        rosie_str_ieq(name, "MCP_TOOL") || rosie_str_ieq(name, "CALL_TOOL") ||
        rosie_str_ieq(name, "PTY_RUN") || rosie_str_ieq(name, "PTY_SEND") ||
        rosie_str_ieq(name, "PTY_READ")) return ROSIE_AG_TOOL;
    if (rosie_str_ieq(name, "GUIDE") || rosie_str_ieq(name, "HIGHLIGHT") ||
        rosie_str_ieq(name, "POINT") || rosie_str_ieq(name, "SHOW_ME")) return ROSIE_AG_GUIDE;
    if (rosie_str_ieq(name, "DONE")    || rosie_str_ieq(name, "FINISH")) return ROSIE_AG_DONE;
    if (rosie_str_ieq(name, "ABORT"))  return ROSIE_AG_ABORT;
    return ROSIE_AG_NONE;
}

static const char *extract_quoted_or_rest(const char *p, char *out, size_t cap) {
    while (*p && isspace((unsigned char)*p)) p++;
    size_t n = 0;
    if (*p == '"' || *p == '\'') {
        char q = *p++;
        while (*p && *p != q && n + 1 < cap) {
            if (*p == '\\' && p[1]) p++;
            out[n++] = *p++;
        }
        if (*p == q) p++;
    } else {
        while (*p && *p != '\n' && *p != '\r' && n + 1 < cap) {
            out[n++] = *p++;
        }
        while (n > 0 && isspace((unsigned char)out[n - 1])) n--;
    }
    out[n] = '\0';
    return p;
}

bool rosie_agent_parse_action(const char *raw, RosieAgentAction *out) {
    if (!raw || !out) return false;
    memset(out, 0, sizeof(*out));

    /* 1) Preferred JSON object parsing */
    const char *brace = strchr(raw, '{');
    if (brace) {
        char act_name[32] = "";
        if (extract_json_str(brace, "action", act_name, sizeof(act_name))) {
            out->kind = map_action_name(act_name);
            (void)extract_json_str(brace, "thought", out->thought, sizeof(out->thought));
            int32_t iv = 0;
            if (extract_json_int(brace, "id", &iv) && iv > 0) out->a11y_id = (uint32_t)iv;
            if (!extract_json_str(brace, "arg", out->arg1, sizeof(out->arg1))) {
                if (!extract_json_str(brace, "target", out->arg1, sizeof(out->arg1))) {
                    if (!extract_json_str(brace, "text", out->arg1, sizeof(out->arg1))) {
                        if (!extract_json_str(brace, "cmd", out->arg1, sizeof(out->arg1))) {
                            (void)extract_json_str(brace, "message", out->arg1, sizeof(out->arg1));
                        }
                    }
                }
            }
            (void)extract_json_str(brace, "arg2", out->arg2, sizeof(out->arg2));
            /* For TOOL actions, also accept raw JSON object in `"args":{...}` / `"arguments":{...}` or `"arg2":{...}` */
            if (out->kind == ROSIE_AG_TOOL) {
                if (rosie_str_ieq(act_name, "PTY_RUN") || rosie_str_ieq(act_name, "PTY_SEND") ||
                    rosie_str_ieq(act_name, "PTY_READ")) {
                    char orig_arg[256];
                    rosie_strlcpy(orig_arg, out->arg1, sizeof(orig_arg));
                    if (rosie_str_ieq(act_name, "PTY_RUN"))       rosie_strlcpy(out->arg1, "pty_run", sizeof(out->arg1));
                    else if (rosie_str_ieq(act_name, "PTY_SEND")) rosie_strlcpy(out->arg1, "pty_send", sizeof(out->arg1));
                    else                                          rosie_strlcpy(out->arg1, "pty_read", sizeof(out->arg1));
                    if (!out->arg2[0] && orig_arg[0]) {
                        if (orig_arg[0] == '{') rosie_strlcpy(out->arg2, orig_arg, sizeof(out->arg2));
                        else snprintf(out->arg2, sizeof(out->arg2), "{\"cmd\":\"%.220s\"}", orig_arg);
                    }
                }
                if (!out->arg2[0]) {
                    const char *ak = strstr(brace, "\"args\"");
                    if (!ak) ak = strstr(brace, "\"arguments\"");
                    if (!ak) ak = strstr(brace, "\"arg2\"");
                    if (ak) {
                        const char *ob = strchr(ak, '{');
                        if (ob) {
                            int dep = 0;
                            bool ins = false;
                            const char *ep = ob;
                            while (*ep) {
                                if (ins) { if (*ep == '\\' && ep[1]) ep++; else if (*ep == '"') ins = false; }
                                else if (*ep == '"') ins = true;
                                else if (*ep == '{') dep++;
                                else if (*ep == '}') { dep--; if (dep == 0) { ep++; break; } }
                                ep++;
                            }
                            size_t olen = (size_t)(ep - ob);
                            if (olen >= sizeof(out->arg2)) olen = sizeof(out->arg2) - 1u;
                            memcpy(out->arg2, ob, olen);
                            out->arg2[olen] = '\0';
                        }
                    }
                }
            }
            if (strstr(brace, "\"submit\":true") || strstr(brace, "\"submit\": true")) {
                out->submit = true;
            }
            /* Guard against 4B mashing `"arg2":"submit":true` on TYPE actions! */
            if (out->kind == ROSIE_AG_TYPE && out->arg1[0] &&
                (rosie_str_ieq(out->arg2, "submit") || rosie_str_ieq(out->arg2, "true") ||
                 rosie_str_ieq(out->arg2, "false"))) {
                out->arg2[0] = '\0';
            }
            if (out->kind == ROSIE_AG_WORKSPACE && !out->arg1[0] && out->a11y_id > 0u) {
                snprintf(out->arg1, sizeof(out->arg1), "%u", out->a11y_id);
            } else if (out->kind == ROSIE_AG_SCROLL) {
                int32_t amt = 3;
                if (extract_json_int(brace, "amount", &amt)) {
                    if (amt < 1) amt = 1;
                    if (amt > 10) amt = 10;
                } else if (out->arg2[0]) {
                    int a2 = atoi(out->arg2);
                    if (a2 > 0 && a2 <= 10) amt = a2;
                }
                out->scroll_dy = (strstr(out->arg1, "up") || strstr(out->arg1, "UP")) ? -amt : amt;
            } else if (out->kind == ROSIE_AG_SCROLL_AT) {
                int32_t amt = 4;
                if (extract_json_int(brace, "amount", &amt)) {
                    if (amt < 1) amt = 1;
                    if (amt > 12) amt = 12;
                }
                out->scroll_dy = (strstr(out->arg2, "up") || strstr(out->arg2, "UP")) ? -amt : amt;
            } else if (out->kind == ROSIE_AG_SCROLL_UNTIL) {
                out->scroll_dy = (strstr(out->arg2, "up") || strstr(out->arg2, "UP")) ? -4 : 4;
            } else if (out->kind == ROSIE_AG_WATCH) {
                int32_t sec = 8;
                int32_t parsed = 0;
                if (extract_json_int(brace, "seconds", &parsed) && parsed > 0) {
                    sec = parsed;
                } else if (extract_json_int(brace, "id", &parsed) && parsed > 0) {
                    sec = parsed;
                } else if (isdigit((unsigned char)out->arg1[0])) {
                    int s1 = atoi(out->arg1);
                    if (s1 > 0) sec = s1;
                }
                if (sec < 3) sec = 3;
                if (sec > 60) sec = 60;
                out->watch_secs = (uint32_t)sec;
            } else if (out->kind == ROSIE_AG_CLICK_A11Y && out->a11y_id == 0u && out->arg1[0]) {
                if (isdigit((unsigned char)out->arg1[0])) {
                    out->a11y_id = (uint32_t)atoi(out->arg1);
                } else if (out->arg1[0] == '[' && isdigit((unsigned char)out->arg1[1])) {
                    out->a11y_id = (uint32_t)atoi(out->arg1 + 1);
                } else {
                    out->kind = ROSIE_AG_FIND_CLICK;
                }
            }
            return out->kind != ROSIE_AG_NONE;
        }
    }

    /* 2) Fallback crisp 1-line command parser (`CLICK 3`, `FOCUS_WIN "chrome"`, etc.) */
    const char *p = raw;
    while (*p && isspace((unsigned char)*p)) p++;
    char verb[32] = "";
    size_t vn = 0;
    while (*p && !isspace((unsigned char)*p) && vn + 1 < sizeof(verb)) verb[vn++] = *p++;
    verb[vn] = '\0';
    out->kind = map_action_name(verb);
    if (out->kind == ROSIE_AG_NONE) return false;

    while (*p && isspace((unsigned char)*p)) p++;
    if (out->kind == ROSIE_AG_CLICK_A11Y) {
        if (isdigit((unsigned char)*p)) {
            out->a11y_id = (uint32_t)strtoul(p, NULL, 10);
        } else {
            out->kind = ROSIE_AG_FIND_CLICK;
            extract_quoted_or_rest(p, out->arg1, sizeof(out->arg1));
        }
    } else if (out->kind == ROSIE_AG_TYPE) {
        if (isdigit((unsigned char)*p)) {
            char *endp = NULL;
            out->a11y_id = (uint32_t)strtoul(p, &endp, 10);
            p = endp ? endp : p;
        }
        extract_quoted_or_rest(p, out->arg1, sizeof(out->arg1));
    } else if (out->kind == ROSIE_AG_SCROLL) {
        char dir[16] = "down";
        size_t dn = 0;
        while (*p && !isspace((unsigned char)*p) && dn + 1 < sizeof(dir)) dir[dn++] = *p++;
        dir[dn] = '\0';
        int amt = 3;
        while (*p && isspace((unsigned char)*p)) p++;
        if (isdigit((unsigned char)*p)) amt = atoi(p);
        if (amt < 1) amt = 1;
        if (amt > 10) amt = 10;
        out->scroll_dy = rosie_str_ieq(dir, "up") ? -amt : amt;
    } else if (out->kind == ROSIE_AG_WATCH) {
        int sec = atoi(p);
        if (sec < 1) sec = 3;
        if (sec > 30) sec = 30;
        out->watch_secs = (uint32_t)sec;
        while (*p && (isdigit((unsigned char)*p) || isspace((unsigned char)*p))) p++;
        extract_quoted_or_rest(p, out->arg1, sizeof(out->arg1));
    } else {
        extract_quoted_or_rest(p, out->arg1, sizeof(out->arg1));
    }
    return true;
}
