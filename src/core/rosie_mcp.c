/* Pure C17 Native Model Context Protocol (MCP) Client Implementation. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "core/rosie_mcp.h"
#include "core/rosie_base.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

struct RosieMcpClient {
    char         name[64];
    bool         connected;
    uint32_t     next_id;
    RosieMcpTool tools[ROSIE_MCP_MAX_TOOLS];
    uint32_t     n_tools;
    char         rx_buf[16384];
    size_t       rx_len;
#ifdef _WIN32
    HANDLE       h_proc;
    HANDLE       h_in_wr;
    HANDLE       h_out_rd;
#else
    pid_t        pid;
    int          in_fd;
    int          out_fd;
#endif
};

/* ---------- Pure JSON Helpers for MCP JSON-RPC 2.0 ---------- */

static const char *mcp_find_key_in(const char *s, const char *end, const char *key) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t plen = strlen(pat);
    const char *p = s;
    while (p && (!end || p < end)) {
        const char *hit = strstr(p, pat);
        if (!hit || (end && hit >= end)) return NULL;
        const char *q = hit + plen;
        while (*q && (!end || q < end) && (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n')) q++;
        if (*q == ':') {
            q++;
            while (*q && (!end || q < end) && (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n')) q++;
            return q;
        }
        p = hit + 1;
    }
    return NULL;
}

static bool mcp_read_json_str(const char *val, const char *end, char *out, size_t cap) {
    if (!val || *val != '"' || !out || cap == 0u) return false;
    val++;
    size_t k = 0u;
    while (*val && (!end || val < end) && *val != '"') {
        if (*val == '\\' && val[1]) {
            val++;
            char c = *val;
            if (c == 'n') c = '\n';
            else if (c == 't') c = ' ';
            else if (c == 'r') { val++; continue; }
            if (k + 1u < cap) out[k++] = c;
        } else {
            if (k + 1u < cap) out[k++] = *val;
        }
        val++;
    }
    out[k] = '\0';
    return true;
}

/* Find matching closing brace/bracket for object/array starting at `*open`. */
static const char *mcp_find_matching(const char *open, const char *limit) {
    if (!open || (*open != '{' && *open != '[')) return NULL;
    char ch_open = *open;
    char ch_close = (ch_open == '{') ? '}' : ']';
    int depth = 0;
    bool in_str = false;
    for (const char *p = open; *p && (!limit || p < limit); p++) {
        if (in_str) {
            if (*p == '\\' && p[1]) { p++; continue; }
            if (*p == '"') in_str = false;
            continue;
        }
        if (*p == '"') { in_str = true; continue; }
        if (*p == ch_open) depth++;
        else if (*p == ch_close) {
            depth--;
            if (depth == 0) return p;
        }
    }
    return NULL;
}

uint32_t rosie_mcp_parse_tools_list_json(const char *json, RosieMcpTool *out, uint32_t max_tools) {
    if (!json || !out || max_tools == 0u) return 0u;
    const char *tools_val = mcp_find_key_in(json, NULL, "tools");
    if (!tools_val || *tools_val != '[') return 0u;
    const char *arr_end = mcp_find_matching(tools_val, NULL);
    if (!arr_end) return 0u;

    uint32_t n = 0u;
    const char *p = tools_val + 1;
    while (p < arr_end && n < max_tools) {
        while (p < arr_end && *p != '{') p++;
        if (p >= arr_end) break;
        const char *obj_end = mcp_find_matching(p, arr_end);
        if (!obj_end) break;

        RosieMcpTool t;
        memset(&t, 0, sizeof(t));
        const char *nv = mcp_find_key_in(p, obj_end, "name");
        const char *dv = mcp_find_key_in(p, obj_end, "description");
        if (nv && mcp_read_json_str(nv, obj_end, t.name, sizeof(t.name)) && t.name[0]) {
            if (dv) (void)mcp_read_json_str(dv, obj_end, t.description, sizeof(t.description));

            /* Extract compact property names from inputSchema.properties for LLM arg guidance */
            const char *props = mcp_find_key_in(p, obj_end, "properties");
            if (props && *props == '{') {
                const char *pend = mcp_find_matching(props, obj_end);
                if (pend) {
                    RosieStr hint;
                    rosie_str_init(&hint, 128u);
                    const char *q = props + 1;
                    int depth = 0;
                    bool in_s = false;
                    while (q < pend) {
                        if (in_s) {
                            if (*q == '\\' && q[1]) q++;
                            else if (*q == '"') in_s = false;
                            q++;
                            continue;
                        }
                        if (*q == '{' || *q == '[') { depth++; q++; continue; }
                        if (*q == '}' || *q == ']') { if (depth > 0) depth--; q++; continue; }
                        if (*q == '"' && depth == 0) {
                            char pname[48] = "";
                            if (mcp_read_json_str(q, pend, pname, sizeof(pname)) && pname[0]) {
                                const char *after = strchr(q + 1, '"');
                                if (after) {
                                    const char *col = after + 1;
                                    while (col < pend && isspace((unsigned char)*col)) col++;
                                    if (col < pend && *col == ':') {
                                        if (hint.len > 0u) rosie_str_append(&hint, ", ");
                                        rosie_str_append(&hint, pname);
                                    }
                                    q = after + 1;
                                    continue;
                                }
                            }
                        }
                        q++;
                    }
                    rosie_strlcpy(t.args_hint, hint.data ? hint.data : "", sizeof(t.args_hint));
                    rosie_str_clear(&hint);
                }
            }
            out[n++] = t;
        }
        p = obj_end + 1;
    }
    return n;
}

bool rosie_mcp_parse_tool_result_json(const char *json, char *out, size_t out_cap) {
    if (!json || !out || out_cap == 0u) return false;
    out[0] = '\0';
    if (mcp_find_key_in(json, NULL, "error") != NULL) return false;

    const char *res = mcp_find_key_in(json, NULL, "result");
    const char *scope = res ? res : json;
    const char *content = mcp_find_key_in(scope, NULL, "content");
    if (content && *content == '[') {
        const char *cend = mcp_find_matching(content, NULL);
        if (cend) {
            RosieStr acc;
            rosie_str_init(&acc, 512u);
            const char *p = content + 1;
            while (p < cend) {
                while (p < cend && *p != '{') p++;
                if (p >= cend) break;
                const char *oe = mcp_find_matching(p, cend);
                if (!oe) break;
                const char *tv = mcp_find_key_in(p, oe, "text");
                if (tv && *tv == '"') {
                    char chunk[1024] = "";
                    if (mcp_read_json_str(tv, oe, chunk, sizeof(chunk)) && chunk[0]) {
                        if (acc.len > 0u) rosie_str_append_char(&acc, '\n');
                        rosie_str_append(&acc, chunk);
                    }
                }
                p = oe + 1;
            }
            if (acc.len > 0u) {
                rosie_strlcpy(out, acc.data, out_cap);
                rosie_str_clear(&acc);
                return true;
            }
            rosie_str_clear(&acc);
        }
    }
    /* Fallback: plain string result or structured result */
    const char *tv = mcp_find_key_in(scope, NULL, "text");
    if (tv && mcp_read_json_str(tv, NULL, out, out_cap) && out[0]) return true;
    return false;
}

/* ---------- Portable Stdio JSON-RPC 2.0 Transport ---------- */

static bool mcp_write_line(RosieMcpClient *c, const char *json_line) {
    if (!c || !json_line) return false;
    size_t len = strlen(json_line);
    char *buf = (char *)malloc(len + 2u);
    if (!buf) return false;
    memcpy(buf, json_line, len);
    buf[len] = '\n';
    buf[len + 1u] = '\0';
    bool ok = false;
#ifdef _WIN32
    if (c->h_in_wr) {
        DWORD wr = 0;
        ok = WriteFile(c->h_in_wr, buf, (DWORD)(len + 1u), &wr, NULL) && wr == (DWORD)(len + 1u);
    }
#else
    if (c->in_fd >= 0) {
        size_t sent = 0u;
        ok = true;
        while (sent < len + 1u) {
            ssize_t n = write(c->in_fd, buf + sent, (len + 1u) - sent);
            if (n < 0) {
                if (errno == EINTR) continue;
                ok = false;
                break;
            }
            sent += (size_t)n;
        }
    }
#endif
    free(buf);
    return ok;
}

static bool mcp_read_response_id(RosieMcpClient *c, uint32_t expected_id,
                                 char *out, size_t out_cap, int timeout_ms) {
    if (!c || !out || out_cap == 0u) return false;
    out[0] = '\0';
    if (timeout_ms <= 0) timeout_ms = 3000;
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000LL;
    char id_pat1[32], id_pat2[32];
    snprintf(id_pat1, sizeof(id_pat1), "\"id\":%u", expected_id);
    snprintf(id_pat2, sizeof(id_pat2), "\"id\": %u", expected_id);

    while (rosie_time_monotonic_us() < deadline) {
        /* Scan already buffered lines first */
        char *nl = (char *)memchr(c->rx_buf, '\n', c->rx_len);
        while (nl) {
            size_t llen = (size_t)(nl - c->rx_buf);
            char line[8192];
            size_t cp = llen < sizeof(line) - 1u ? llen : sizeof(line) - 1u;
            memcpy(line, c->rx_buf, cp);
            line[cp] = '\0';
            size_t rem = c->rx_len - (llen + 1u);
            if (rem > 0u) memmove(c->rx_buf, nl + 1, rem);
            c->rx_len = rem;
            c->rx_buf[c->rx_len] = '\0';

            if (strstr(line, id_pat1) || strstr(line, id_pat2)) {
                rosie_strlcpy(out, line, out_cap);
                return true;
            }
            nl = (char *)memchr(c->rx_buf, '\n', c->rx_len);
        }

        int rem_ms = (int)((deadline - rosie_time_monotonic_us()) / 1000LL);
        if (rem_ms <= 0) break;
        if (rem_ms > 50) rem_ms = 50;

        char chunk[1024];
        size_t got = 0u;
#ifdef _WIN32
        DWORD avail = 0;
        if (c->h_out_rd && PeekNamedPipe(c->h_out_rd, NULL, 0, NULL, &avail, NULL) && avail > 0) {
            DWORD rd = 0;
            DWORD want = avail < (DWORD)sizeof(chunk) ? avail : (DWORD)sizeof(chunk);
            if (ReadFile(c->h_out_rd, chunk, want, &rd, NULL) && rd > 0) got = (size_t)rd;
        } else {
            Sleep(10);
        }
#else
        struct pollfd pfd;
        pfd.fd = c->out_fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, rem_ms);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            ssize_t n = read(c->out_fd, chunk, sizeof(chunk));
            if (n > 0) got = (size_t)n;
            else if (n == 0) break;
        } else if (pr > 0 && (pfd.revents & (POLLHUP | POLLERR))) {
            break;
        }
#endif
        if (got > 0u) {
            if (c->rx_len + got >= sizeof(c->rx_buf)) {
                c->rx_len = 0u;
            }
            memcpy(c->rx_buf + c->rx_len, chunk, got);
            c->rx_len += got;
            c->rx_buf[c->rx_len] = '\0';
        }
    }
    return false;
}

RosieMcpClient *rosie_mcp_connect_stdio(const char *server_name,
                                        const char *const *argv,
                                        int timeout_ms) {
    if (!argv || !argv[0] || !argv[0][0]) return NULL;
    RosieMcpClient *c = (RosieMcpClient *)calloc(1u, sizeof(RosieMcpClient));
    if (!c) return NULL;
    rosie_strlcpy(c->name, (server_name && *server_name) ? server_name : "mcp", sizeof(c->name));
    c->next_id = 1u;
#ifndef _WIN32
    c->pid    = -1;
    c->in_fd  = -1;
    c->out_fd = -1;
#endif

#ifdef _WIN32
    SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };
    HANDLE in_rd = NULL, in_wr = NULL, out_rd = NULL, out_wr = NULL;
    if (!CreatePipe(&in_rd, &in_wr, &sa, 0) || !CreatePipe(&out_rd, &out_wr, &sa, 0)) {
        if (in_rd) CloseHandle(in_rd);
        if (in_wr) CloseHandle(in_wr);
        if (out_rd) CloseHandle(out_rd);
        if (out_wr) CloseHandle(out_wr);
        free(c);
        return NULL;
    }
    SetHandleInformation(in_wr, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);

    RosieStr cmd;
    rosie_str_init(&cmd, 256u);
    for (int i = 0; argv[i]; i++) {
        if (i > 0) rosie_str_append_char(&cmd, ' ');
        bool has_sp = (strchr(argv[i], ' ') != NULL);
        if (has_sp) rosie_str_append_char(&cmd, '"');
        rosie_str_append(&cmd, argv[i]);
        if (has_sp) rosie_str_append_char(&cmd, '"');
    }
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput  = in_rd;
    si.hStdOutput = out_wr;
    si.hStdError  = GetStdHandle(STD_ERROR_HANDLE);

    BOOL spawned = CreateProcessA(NULL, cmd.data, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                                  NULL, NULL, &si, &pi);
    rosie_str_clear(&cmd);
    CloseHandle(in_rd);
    CloseHandle(out_wr);
    if (!spawned) {
        CloseHandle(in_wr);
        CloseHandle(out_rd);
        free(c);
        return NULL;
    }
    CloseHandle(pi.hThread);
    c->h_proc   = pi.hProcess;
    c->h_in_wr  = in_wr;
    c->h_out_rd = out_rd;
#else
    int p_in[2] = { -1, -1 }, p_out[2] = { -1, -1 };
    if (pipe(p_in) != 0 || pipe(p_out) != 0) {
        if (p_in[0] >= 0) { close(p_in[0]); close(p_in[1]); }
        free(c);
        return NULL;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(p_in[0]); close(p_in[1]);
        close(p_out[0]); close(p_out[1]);
        free(c);
        return NULL;
    }
    if (pid == 0) {
        close(p_in[1]);
        close(p_out[0]);
        (void)dup2(p_in[0], STDIN_FILENO);
        (void)dup2(p_out[1], STDOUT_FILENO);
        close(p_in[0]);
        close(p_out[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { (void)dup2(devnull, STDERR_FILENO); close(devnull); }
        char *args[32];
        int n = 0;
        while (argv[n] && n < 31) { args[n] = (char *)argv[n]; n++; }
        args[n] = NULL;
        execvp(args[0], args);
        _exit(127);
    }
    close(p_in[0]);
    close(p_out[1]);
    int fl = fcntl(p_out[0], F_GETFL, 0);
    if (fl >= 0) (void)fcntl(p_out[0], F_SETFL, fl | O_NONBLOCK);
    c->pid    = pid;
    c->in_fd  = p_in[1];
    c->out_fd = p_out[0];
#endif

    /* MCP Handshake: initialize -> notifications/initialized -> tools/list */
    uint32_t init_id = c->next_id++;
    char req[512];
    snprintf(req, sizeof(req),
             "{\"jsonrpc\":\"2.0\",\"id\":%u,\"method\":\"initialize\","
             "\"params\":{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{},"
             "\"clientInfo\":{\"name\":\"rosie\",\"version\":\"1.0\"}}}",
             init_id);
    char resp[8192] = "";
    int to = timeout_ms > 0 ? timeout_ms : 3000;
    if (!mcp_write_line(c, req) || !mcp_read_response_id(c, init_id, resp, sizeof(resp), to)) {
        rosie_mcp_close(c);
        return NULL;
    }
    (void)mcp_write_line(c, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}");

    uint32_t list_id = c->next_id++;
    snprintf(req, sizeof(req),
             "{\"jsonrpc\":\"2.0\",\"id\":%u,\"method\":\"tools/list\",\"params\":{}}", list_id);
    if (mcp_write_line(c, req) && mcp_read_response_id(c, list_id, resp, sizeof(resp), to)) {
        c->n_tools = rosie_mcp_parse_tools_list_json(resp, c->tools, ROSIE_MCP_MAX_TOOLS);
    }
    c->connected = true;
    return c;
}

void rosie_mcp_close(RosieMcpClient *c) {
    if (!c) return;
    c->connected = false;
#ifdef _WIN32
    if (c->h_in_wr)  CloseHandle(c->h_in_wr);
    if (c->h_out_rd) CloseHandle(c->h_out_rd);
    if (c->h_proc) {
        if (WaitForSingleObject(c->h_proc, 100) != WAIT_OBJECT_0) TerminateProcess(c->h_proc, 0);
        CloseHandle(c->h_proc);
    }
#else
    if (c->in_fd >= 0)  close(c->in_fd);
    if (c->out_fd >= 0) close(c->out_fd);
    if (c->pid > 0) {
        (void)kill(c->pid, SIGTERM);
        for (int i = 0; i < 15; i++) {
            int st = 0;
            if (waitpid(c->pid, &st, WNOHANG) == c->pid) { c->pid = -1; break; }
            rosie_sleep_ms(10);
        }
        if (c->pid > 0) {
            (void)kill(c->pid, SIGKILL);
            int st = 0;
            (void)waitpid(c->pid, &st, 0);
        }
    }
#endif
    free(c);
}

bool rosie_mcp_is_connected(const RosieMcpClient *c) { return c && c->connected; }
const char *rosie_mcp_server_name(const RosieMcpClient *c) { return c ? c->name : ""; }
uint32_t rosie_mcp_tool_count(const RosieMcpClient *c) { return c ? c->n_tools : 0u; }
const RosieMcpTool *rosie_mcp_tool_at(const RosieMcpClient *c, uint32_t idx) {
    return (c && idx < c->n_tools) ? &c->tools[idx] : NULL;
}

bool rosie_mcp_call_tool(RosieMcpClient *c, const char *tool_name, const char *args_json,
                         char *out, size_t out_cap, int timeout_ms) {
    if (!c || !c->connected || !tool_name || !*tool_name || !out || out_cap == 0u) return false;
    out[0] = '\0';
    const char *args = (args_json && *args_json) ? args_json : "{}";
    while (*args && isspace((unsigned char)*args)) args++;
    if (*args != '{') args = "{}";

    uint32_t id = c->next_id++;
    RosieStr req;
    rosie_str_init(&req, 256u);
    rosie_str_append_fmt(&req, "{\"jsonrpc\":\"2.0\",\"id\":%u,\"method\":\"tools/call\",\"params\":{\"name\":\"", id);
    rosie_json_append_escaped(&req, tool_name);
    rosie_str_append(&req, "\",\"arguments\":");
    rosie_str_append(&req, args);
    rosie_str_append(&req, "}}");

    char resp[8192] = "";
    bool ok = mcp_write_line(c, req.data) &&
              mcp_read_response_id(c, id, resp, sizeof(resp), timeout_ms > 0 ? timeout_ms : 5000) &&
              rosie_mcp_parse_tool_result_json(resp, out, out_cap);
    rosie_str_clear(&req);
    return ok;
}

/* ---------- Multi-Server MCP Hub + RosieBridgeRegistry Integration ---------- */

void rosie_mcp_hub_init(RosieMcpHub *hub) {
    if (!hub) return;
    memset(hub, 0, sizeof(*hub));
}

void rosie_mcp_hub_shutdown(RosieMcpHub *hub) {
    if (!hub) return;
    for (uint32_t i = 0u; i < hub->count; i++) {
        rosie_mcp_close(hub->clients[i]);
        hub->clients[i] = NULL;
    }
    hub->count = 0u;
}

bool rosie_mcp_hub_add_stdio(RosieMcpHub *hub, const char *name,
                             const char *const *argv, int timeout_ms) {
    if (!hub || hub->count >= ROSIE_MCP_MAX_SERVERS) return false;
    RosieMcpClient *c = rosie_mcp_connect_stdio(name, argv, timeout_ms);
    if (!c) return false;
    hub->clients[hub->count++] = c;
    return true;
}

uint32_t rosie_mcp_hub_load_config(RosieMcpHub *hub, const char *json_path, int timeout_ms) {
    if (!hub || !json_path || !*json_path) return 0u;
    char *raw = rosie_fs_read_file(json_path, NULL);
    if (!raw) return 0u;

    uint32_t loaded = 0u;
    const char *servers = mcp_find_key_in(raw, NULL, "mcpServers");
    if (servers && *servers == '{') {
        const char *send = mcp_find_matching(servers, NULL);
        if (send) {
            const char *p = servers + 1;
            while (p < send && hub->count < ROSIE_MCP_MAX_SERVERS) {
                while (p < send && *p != '"') p++;
                if (p >= send) break;
                char sname[64] = "";
                if (!mcp_read_json_str(p, send, sname, sizeof(sname))) break;
                const char *brace = strchr(p + 1, '{');
                if (!brace || brace >= send) break;
                const char *bend = mcp_find_matching(brace, send);
                if (!bend) break;

                char cmd[256] = "";
                const char *cv = mcp_find_key_in(brace, bend, "command");
                if (cv && mcp_read_json_str(cv, bend, cmd, sizeof(cmd)) && cmd[0]) {
                    char arg_bufs[16][256];
                    const char *argv[18];
                    int argc = 0;
                    argv[argc++] = cmd;

                    const char *av = mcp_find_key_in(brace, bend, "args");
                    if (av && *av == '[') {
                        const char *aend = mcp_find_matching(av, bend);
                        if (aend) {
                            const char *aq = av + 1;
                            while (aq < aend && argc < 17) {
                                while (aq < aend && *aq != '"') aq++;
                                if (aq >= aend) break;
                                if (mcp_read_json_str(aq, aend, arg_bufs[argc - 1], sizeof(arg_bufs[0]))) {
                                    argv[argc] = arg_bufs[argc - 1];
                                    argc++;
                                }
                                aq++;
                                while (aq < aend && *aq != '"') {
                                    if (*aq == '\\' && aq[1]) aq++;
                                    aq++;
                                }
                                if (aq < aend) aq++;
                            }
                        }
                    }
                    argv[argc] = NULL;
                    if (rosie_mcp_hub_add_stdio(hub, sname, argv, timeout_ms)) {
                        loaded++;
                    }
                }
                p = bend + 1;
            }
        }
    }
    free(raw);
    return loaded;
}

static bool mcp_hub_is_ready(void *ctx) {
    const RosieMcpHub *hub = (const RosieMcpHub *)ctx;
    if (!hub) return false;
    for (uint32_t i = 0u; i < hub->count; i++) {
        if (rosie_mcp_is_connected(hub->clients[i]) && hub->clients[i]->n_tools > 0u) return true;
    }
    return false;
}

static size_t mcp_hub_format_tools(void *ctx, char *out, size_t out_cap) {
    const RosieMcpHub *hub = (const RosieMcpHub *)ctx;
    if (!hub || !out || out_cap == 0u) return 0u;
    out[0] = '\0';
    RosieStr s;
    rosie_str_init(&s, 512u);
    for (uint32_t i = 0u; i < hub->count; i++) {
        const RosieMcpClient *c = hub->clients[i];
        if (!rosie_mcp_is_connected(c)) continue;
        for (uint32_t j = 0u; j < c->n_tools; j++) {
            const RosieMcpTool *t = &c->tools[j];
            if (s.len + 120u >= out_cap) break;
            if (t->args_hint[0]) {
                rosie_str_append_fmt(&s, "  - %s: %.90s (args: %s)\n",
                                     t->name, t->description[0] ? t->description : "MCP tool", t->args_hint);
            } else {
                rosie_str_append_fmt(&s, "  - %s: %.100s\n",
                                     t->name, t->description[0] ? t->description : "MCP tool");
            }
        }
    }
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t n = strlen(out);
    rosie_str_clear(&s);
    return n;
}

static bool mcp_hub_call_tool(void *ctx, const char *tool_name, const char *args_json,
                              char *out, size_t out_cap, int timeout_ms) {
    RosieMcpHub *hub = (RosieMcpHub *)ctx;
    if (!hub || !tool_name || !*tool_name) return false;
    for (uint32_t i = 0u; i < hub->count; i++) {
        RosieMcpClient *c = hub->clients[i];
        if (!rosie_mcp_is_connected(c)) continue;
        for (uint32_t j = 0u; j < c->n_tools; j++) {
            if (rosie_str_ieq(c->tools[j].name, tool_name)) {
                return rosie_mcp_call_tool(c, c->tools[j].name, args_json, out, out_cap, timeout_ms);
            }
        }
    }
    return false;
}

bool rosie_mcp_hub_attach(RosieBridgeRegistry *reg, RosieMcpHub *hub, int priority) {
    if (!reg || !hub) return false;
    RosieBridgeProvider prov;
    memset(&prov, 0, sizeof(prov));
    prov.name         = "mcp";
    prov.kind         = ROSIE_BR_KIND_MCP;
    prov.caps         = ROSIE_BR_CAP_TOOLS | ROSIE_BR_CAP_BACKGROUND;
    prov.priority     = priority;
    prov.ctx          = hub;
    prov.is_ready     = mcp_hub_is_ready;
    prov.format_tools = mcp_hub_format_tools;
    prov.call_tool    = mcp_hub_call_tool;
    return rosie_bridges_register(reg, &prov);
}
