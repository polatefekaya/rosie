/* Rosie REAL Gemma 4 E4B Universal Multi-Bridge End-to-End Benchmark (`make cu-bridges-e2e`).
 *
 * ZERO mock LLM decisions! Every single tool call, action, and final answer is generated live
 * by local Gemma 4 E4B on GPU via `llama.cpp`, exercising ALL 5 universal bridges:
 *
 *   B-1: Live POSIX PTY Bridge + OSC 133 Background Command Execution (zero focus theft)
 *   B-2: Live Real JSON-RPC 2.0 MCP Server Tool Discovery & Multi-Tool Chaining
 *   B-3: Live Loopback CDP Bridge (Electron / WebView2 Runtime.evaluate observe/type/click/read)
 *   B-4: Live Universal IDE Bridge Protocol (LSP Diagnostics + File Context Readout)
 *   B-5: 3-Bridge Cross-Ecosystem Mission (MCP -> POSIX PTY -> Browser/CDP Submit)
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_agent.h"
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_cu_bridge.h"
#include "core/rosie_cu_bridges.h"
#include "core/rosie_cu_cdp.h"
#include "core/rosie_cu_pty.h"
#include "core/rosie_gemma_ctx.h"
#include "core/rosie_mcp.h"
#include "core/rosie_tls.h"
#include "core/rosie_ws.h"

#include <ctype.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static bool ci_has(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t k = 0u;
        while (k < nl && p[k] &&
               tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k])) {
            k++;
        }
        if (k == nl) return true;
    }
    return false;
}

/* ---------- Live Loopback CDP Electron/WebView2 Target ---------- */

typedef struct {
    RosieSocket   lfd;
    int           port;
    volatile bool stop;
    int           mode; /* 3 = B-3 single-input promote, 5 = B-5 2-input release+checksum */
    char          f1[128];
    char          f2[128];
    bool          foc1;
    bool          foc2;
    bool          submitted;
} LiveCdpArena;

static void cdp_extract_quoted_after(const char *src, const char *marker, char *out, size_t cap) {
    out[0] = '\0';
    const char *p = strstr(src, marker);
    if (!p) return;
    p += strlen(marker);
    while (*p && (*p == ' ' || *p == '\\' || *p == '"')) {
        if (*p == '\\' && p[1] == '"') { p += 2; break; }
        if (*p == '"') { p++; break; }
        p++;
    }
    size_t k = 0u;
    while (*p && k + 1u < cap) {
        if (*p == '\\' && p[1] == '"') break;
        if (*p == '"') break;
        if (*p == '\\' && p[1]) p++;
        out[k++] = *p++;
    }
    out[k] = '\0';
}

static void *live_cdp_thread(void *arg) {
    LiveCdpArena *a = (LiveCdpArena *)arg;
    while (!a->stop) {
        if (!rosie_sock_wait_io(a->lfd, true, false, 25)) continue;
        RosieSocket cfd = rosie_sock_accept(a->lfd, NULL, 0);
        if (cfd == ROSIE_INVALID_SOCKET) continue;

        char req[2048];
        size_t rlen = 0u;
        while (rlen + 1u < sizeof(req) && rosie_sock_wait_io(cfd, true, false, 300)) {
            ssize_t n = recv(cfd, req + rlen, sizeof(req) - 1u - rlen, 0);
            if (n <= 0) break;
            rlen += (size_t)n;
            req[rlen] = '\0';
            if (strstr(req, "\r\n\r\n")) break;
        }
        if (strstr(req, "GET /json/list")) {
            char body[512];
            snprintf(body, sizeof(body),
                     "[{\"id\":\"E1\",\"type\":\"page\",\"webSocketDebuggerUrl\":\"ws://127.0.0.1:%d/devtools/page/E1\"}]",
                     a->port);
            char resp[768];
            snprintf(resp, sizeof(resp),
                     "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                     strlen(body), body);
            (void)send(cfd, resp, strlen(resp), MSG_NOSIGNAL);
            rosie_sock_close(cfd);
            continue;
        }
        if (strstr(req, "Upgrade: websocket")) {
            char acc[64] = "";
            (void)rosie_ws_compute_accept("dGhlIHNhbXBsZSBub25jZQ==", acc, sizeof(acc));
            char hs[256];
            snprintf(hs, sizeof(hs),
                     "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n",
                     acc);
            (void)send(cfd, hs, strlen(hs), MSG_NOSIGNAL);

            RosieWsReader wr;
            rosie_ws_reader_init(&wr, true);
            wr.allow_text = true;
            while (!a->stop) {
                RosieWsEvent ev = rosie_ws_reader_next(&wr);
                if (ev == ROSIE_WS_MSG_NONE) {
                    if (!rosie_sock_wait_io(cfd, true, false, 25)) continue;
                    uint8_t tmp[4096];
                    ssize_t n = recv(cfd, tmp, sizeof(tmp), 0);
                    if (n <= 0) break;
                    rosie_ws_reader_push(&wr, tmp, (size_t)n);
                    continue;
                }
                if (ev != ROSIE_WS_MSG_TEXT) {
                    if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) break;
                    continue;
                }
                char *msg = rosie_strndup((const char *)wr.msg_buf, wr.msg_len);
                int id = 1;
                const char *ip = msg ? strstr(msg, "\"id\":") : NULL;
                if (ip) id = atoi(ip + 5);

                char reply[3072] = "";
                if (msg && strstr(msg, "querySelectorAll")) {
                    char obs[2048];
                    if (a->mode == 3) {
                        if (!a->submitted) {
                            snprintf(obs, sizeof(obs),
                                "{\\\"ok\\\":true,\\\"url\\\":\\\"https://desktop-app.local/release\\\","
                                "\\\"title\\\":\\\"Release Console (Electron)\\\",\\\"width\\\":1280,\\\"height\\\":720,"
                                "\\\"active_editable\\\":%s,\\\"elements\\\":["
                                "{\\\"id\\\":1,\\\"role\\\":\\\"input\\\",\\\"label\\\":\\\"Release Channel\\\",\\\"value\\\":\\\"%s\\\",\\\"x\\\":200,\\\"y\\\":140,\\\"w\\\":280,\\\"h\\\":36,\\\"focused\\\":%s,\\\"editable\\\":true},"
                                "{\\\"id\\\":2,\\\"role\\\":\\\"button\\\",\\\"label\\\":\\\"Promote Build\\\",\\\"value\\\":\\\"\\\",\\\"x\\\":200,\\\"y\\\":200,\\\"w\\\":160,\\\"h\\\":36,\\\"focused\\\":false,\\\"editable\\\":false}"
                                "]}", a->foc1 ? "true" : "false", a->f1, a->foc1 ? "true" : "false");
                        } else {
                            snprintf(obs, sizeof(obs),
                                "{\\\"ok\\\":true,\\\"url\\\":\\\"https://desktop-app.local/promoted\\\","
                                "\\\"title\\\":\\\"Release Promoted\\\",\\\"width\\\":1280,\\\"height\\\":720,"
                                "\\\"active_editable\\\":false,\\\"elements\\\":["
                                "{\\\"id\\\":3,\\\"role\\\":\\\"text\\\",\\\"label\\\":\\\"Status: PROMOTED-V6 (%s)\\\",\\\"value\\\":\\\"\\\",\\\"x\\\":160,\\\"y\\\":140,\\\"w\\\":420,\\\"h\\\":36,\\\"focused\\\":false,\\\"editable\\\":false}"
                                "]}", a->f1);
                        }
                    } else {
                        if (!a->submitted) {
                            snprintf(obs, sizeof(obs),
                                "{\\\"ok\\\":true,\\\"url\\\":\\\"https://deploy-console.local/ship\\\","
                                "\\\"title\\\":\\\"Ship Release Console\\\",\\\"width\\\":1280,\\\"height\\\":720,"
                                "\\\"active_editable\\\":%s,\\\"elements\\\":["
                                "{\\\"id\\\":1,\\\"role\\\":\\\"input\\\",\\\"label\\\":\\\"Release ID\\\",\\\"value\\\":\\\"%s\\\",\\\"x\\\":200,\\\"y\\\":140,\\\"w\\\":280,\\\"h\\\":36,\\\"focused\\\":%s,\\\"editable\\\":true},"
                                "{\\\"id\\\":2,\\\"role\\\":\\\"input\\\",\\\"label\\\":\\\"Checksum\\\",\\\"value\\\":\\\"%s\\\",\\\"x\\\":200,\\\"y\\\":200,\\\"w\\\":280,\\\"h\\\":36,\\\"focused\\\":%s,\\\"editable\\\":true},"
                                "{\\\"id\\\":3,\\\"role\\\":\\\"button\\\",\\\"label\\\":\\\"Ship Now\\\",\\\"value\\\":\\\"\\\",\\\"x\\\":200,\\\"y\\\":260,\\\"w\\\":160,\\\"h\\\":36,\\\"focused\\\":false,\\\"editable\\\":false}"
                                "]}", (a->foc1 || a->foc2) ? "true" : "false",
                                a->f1, a->foc1 ? "true" : "false", a->f2, a->foc2 ? "true" : "false");
                        } else {
                            snprintf(obs, sizeof(obs),
                                "{\\\"ok\\\":true,\\\"url\\\":\\\"https://deploy-console.local/shipped\\\","
                                "\\\"title\\\":\\\"Release Shipped\\\",\\\"width\\\":1280,\\\"height\\\":720,"
                                "\\\"active_editable\\\":false,\\\"elements\\\":["
                                "{\\\"id\\\":4,\\\"role\\\":\\\"text\\\",\\\"label\\\":\\\"Receipt: SHIP-OK-774 (%s / %s)\\\",\\\"value\\\":\\\"\\\",\\\"x\\\":160,\\\"y\\\":140,\\\"w\\\":480,\\\"h\\\":36,\\\"focused\\\":false,\\\"editable\\\":false}"
                                "]}", a->f1, a->f2);
                        }
                    }
                    snprintf(reply, sizeof(reply),
                             "{\"id\":%d,\"result\":{\"result\":{\"type\":\"string\",\"value\":\"%s\"}}}", id, obs);
                } else if (msg && strstr(msg, "el.click()")) {
                    if (strstr(msg, ".get(1)")) { a->foc1 = true; a->foc2 = false; }
                    else if (a->mode == 5 && strstr(msg, ".get(2)")) { a->foc1 = false; a->foc2 = true; }
                    else if ((a->mode == 3 && strstr(msg, ".get(2)")) || (a->mode == 5 && strstr(msg, ".get(3)"))) {
                        a->submitted = true;
                    }
                    snprintf(reply, sizeof(reply), "{\"id\":%d,\"result\":{\"result\":{\"type\":\"string\",\"value\":\"true\"}}}", id);
                } else if (msg && strstr(msg, "el.value=")) {
                    char val[128] = "";
                    cdp_extract_quoted_after(msg, "el.value=", val, sizeof(val));
                    if (strstr(msg, ".get(1)")) { rosie_strlcpy(a->f1, val, sizeof(a->f1)); a->foc1 = true; a->foc2 = false; }
                    else if (strstr(msg, ".get(2)")) { rosie_strlcpy(a->f2, val, sizeof(a->f2)); a->foc1 = false; a->foc2 = true; }
                    else if (a->foc2) rosie_strlcpy(a->f2, val, sizeof(a->f2));
                    else rosie_strlcpy(a->f1, val, sizeof(a->f1));
                    if (strstr(msg, "requestSubmit")) {
                        if (a->mode == 3 && a->f1[0]) a->submitted = true;
                        if (a->mode == 5 && a->f1[0] && a->f2[0]) a->submitted = true;
                    }
                    snprintf(reply, sizeof(reply), "{\"id\":%d,\"result\":{\"result\":{\"type\":\"string\",\"value\":\"true\"}}}", id);
                } else if (msg && strstr(msg, "innerText")) {
                    const char *txt = a->submitted
                        ? (a->mode == 3 ? "Status: PROMOTED-V6" : "Receipt: SHIP-OK-774")
                        : "Ready";
                    snprintf(reply, sizeof(reply), "{\"id\":%d,\"result\":{\"result\":{\"type\":\"string\",\"value\":\"%s\"}}}", id, txt);
                } else {
                    snprintf(reply, sizeof(reply), "{\"id\":%d,\"result\":{\"result\":{\"type\":\"string\",\"value\":\"true\"}}}", id);
                }
                free(msg);
                uint8_t frame[3584];
                size_t flen = rosie_ws_encode_frame(frame, sizeof(frame), ROSIE_WS_OP_TEXT, false,
                                                    (const uint8_t *)reply, strlen(reply));
                if (flen > 0u) (void)send(cfd, frame, flen, MSG_NOSIGNAL);
            }
            rosie_ws_reader_clear(&wr);
        }
        rosie_sock_close(cfd);
    }
    return NULL;
}

/* ---------- Live Loopback IDE Bridge Client (Exact extensions/rosie-ide-bridge protocol) ---------- */

typedef struct {
    uint16_t      port;
    char          token[65];
    volatile bool stop;
} LiveIdeClient;

static void *live_ide_client_thread(void *arg) {
    LiveIdeClient *ic = (LiveIdeClient *)arg;
    RosieSocket fd = rosie_sock_connect("127.0.0.1", (int)ic->port, 2000);
    if (fd == ROSIE_INVALID_SOCKET) return NULL;
    char hs[512];
    int hslen = snprintf(
        hs, sizeof(hs),
        "GET /bridge HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "X-Rosie-Token: %s\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n",
        ic->token
    );
    if (hslen <= 0 || (size_t)hslen >= sizeof(hs)) { rosie_sock_close(fd); return NULL; }
    (void)send(fd, hs, (size_t)hslen, MSG_NOSIGNAL);

    char rbuf[1024]; size_t rlen = 0u; char *hend = NULL;
    while (!hend && rlen + 1u < sizeof(rbuf) && rosie_sock_wait_io(fd, true, false, 1500)) {
        ssize_t n = recv(fd, rbuf + rlen, sizeof(rbuf) - 1u - rlen, 0);
        if (n <= 0) break;
        rlen += (size_t)n; rbuf[rlen] = '\0';
        hend = strstr(rbuf, "\r\n\r\n");
    }
    if (!hend || !strstr(rbuf, "101")) { rosie_sock_close(fd); return NULL; }

    RosieWsReader wr;
    rosie_ws_reader_init(&wr, false);
    wr.allow_text = true;
    size_t hb = (size_t)(hend - rbuf) + 4u;
    if (rlen > hb) rosie_ws_reader_push(&wr, (const uint8_t *)(rbuf + hb), rlen - hb);

    while (!ic->stop) {
        RosieWsEvent ev = rosie_ws_reader_next(&wr);
        if (ev == ROSIE_WS_MSG_NONE) {
            if (!rosie_sock_wait_io(fd, true, false, 20)) continue;
            uint8_t tmp[2048];
            ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
            if (n <= 0) break;
            rosie_ws_reader_push(&wr, tmp, (size_t)n);
            continue;
        }
        if (ev != ROSIE_WS_MSG_TEXT) {
            if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) break;
            continue;
        }
        char *req = rosie_strndup((const char *)wr.msg_buf, wr.msg_len);
        int rid = 0;
        const char *ip = req ? strstr(req, "\"id\":") : NULL;
        if (ip) rid = atoi(ip + 5);
        char resp[2048] = "";
        if (req && strstr(req, "\"op\":\"observe\"")) {
            snprintf(resp, sizeof(resp),
                "{\"id\":%d,\"ok\":true,\"url\":\"ide:///src/net_tls.c:42\",\"title\":\"net_tls.c:42 — IDE\","
                "\"width\":1280,\"height\":720,\"active_editable\":true,\"elements\":["
                "{\"id\":1,\"role\":\"list\",\"label\":\"ERROR net_tls.c:42: undefined symbol tls_ctx\",\"value\":\"/src/net_tls.c\",\"x\":100,\"y\":180,\"w\":640,\"h\":22,\"focused\":false,\"editable\":false}"
                "]}", rid);
        } else if (req && strstr(req, "\"op\":\"read\"")) {
            snprintf(resp, sizeof(resp),
                "{\"id\":%d,\"ok\":true,\"text\":\"FILE: /src/net_tls.c (line 42)\\nDIAG ERROR /src/net_tls.c:42: undefined symbol 'tls_ctx'\"}",
                rid);
        } else {
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true}", rid);
        }
        free(req);
        uint8_t frame[2560];
        size_t flen = rosie_ws_encode_frame(frame, sizeof(frame), ROSIE_WS_OP_TEXT, true,
                                            (const uint8_t *)resp, strlen(resp));
        if (flen > 0u) (void)send(fd, frame, flen, MSG_NOSIGNAL);
    }
    rosie_ws_reader_clear(&wr);
    rosie_sock_close(fd);
    return NULL;
}

/* ---------- Real Gemma 4 E4B Multi-Bridge Host ---------- */

typedef struct {
    RosieConfig         cfg;
    RosieBridgeRegistry *reg;
    RosieBridgeKind     ui_kind;
    int                 llm_calls;
    double              total_llm_ms;
    char                last_raw[384];
} BridgeHost;

static bool bh_list_wins(void *ctx, char *out, size_t cap) {
    (void)ctx;
    rosie_strlcpy(out, "  [ws:1] app (active)", cap);
    return true;
}

static bool bh_capture(void *ctx, RosieSceneGraph *out, uint32_t *chg) {
    BridgeHost *h = (BridgeHost *)ctx;
    rosie_scene_init(out, 1u, 1280, 720, "desktop", "Desktop", (uint64_t)rosie_time_monotonic_us());
    if (h->reg) (void)rosie_bridges_observe(h->reg, out, 1500);
    if (chg) *chg = 1u;
    return true;
}

static bool bh_br_avail(void *ctx) {
    BridgeHost *h = (BridgeHost *)ctx;
    return h->reg && rosie_bridges_ready_count(h->reg, h->ui_kind) > 0u;
}

static bool bh_br_click(void *ctx, uint32_t id, const char *lbl) {
    BridgeHost *h = (BridgeHost *)ctx;
    return h->reg && rosie_bridges_act(h->reg, h->ui_kind, "click", id, lbl, NULL, false, NULL, 0u, 1500);
}

static bool bh_br_type(void *ctx, uint32_t id, const char *txt, bool sub) {
    BridgeHost *h = (BridgeHost *)ctx;
    return h->reg && rosie_bridges_act(h->reg, h->ui_kind, "type", id, txt, NULL, sub, NULL, 0u, 1500);
}

static bool bh_br_nav(void *ctx, const char *url) {
    BridgeHost *h = (BridgeHost *)ctx;
    return h->reg && rosie_bridges_act(h->reg, h->ui_kind, "navigate", 0u, url, NULL, false, NULL, 0u, 1500);
}

static bool bh_br_read(void *ctx, char *out, size_t cap) {
    BridgeHost *h = (BridgeHost *)ctx;
    return h->reg && rosie_bridges_read(h->reg, h->ui_kind, out, cap, 1500);
}

static bool bh_decide_gemma4(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    BridgeHost *h = (BridgeHost *)ctx;
    int64_t t0 = rosie_time_monotonic_us();
    char *resp = rosie_gemma_generate_text(&h->cfg, sys, usr, 0.0f, 320, NULL, NULL);
    h->total_llm_ms += (double)(rosie_time_monotonic_us() - t0) / 1000.0;
    h->llm_calls++;
    if (!resp) return false;
    rosie_strlcpy(h->last_raw, resp, sizeof(h->last_raw));
    rosie_strlcpy(out, resp, cap);
    free(resp);
    return true;
}

static void bh_sleep_zero(void *ctx, uint32_t ms) { (void)ctx; (void)ms; }
static bool bh_noop_key(const char *k) { (void)k; return true; }

static RosieAgentHost make_bh(RosieBridgeRegistry *reg) {
    static const RosieCuInputBackend kIn = { .name = "bh-noop", .key_combo = bh_noop_key };
    RosieAgentHost host;
    memset(&host, 0, sizeof(host));
    host.name             = "real-gemma4-multi-bridge";
    host.list_windows     = bh_list_wins;
    host.capture_scene    = bh_capture;
    host.input            = &kIn;
    host.decide_next      = bh_decide_gemma4;
    host.sleep_ms         = bh_sleep_zero;
    host.bridge_available = bh_br_avail;
    host.bridge_click     = bh_br_click;
    host.bridge_type      = bh_br_type;
    host.bridge_navigate  = bh_br_nav;
    host.bridge_read      = bh_br_read;
    host.bridges          = reg;
    return host;
}

static bool wait_done(RosieAgent *ag, RosieAgentSnapshot *sn) {
    for (int i = 0; i < 12000; i++) {
        RosieAgentState st = rosie_agent_get_state(ag);
        if (st == ROSIE_AGENT_DONE || st == ROSIE_AGENT_FAILED || st == ROSIE_AGENT_STOPPED) break;
        if (st == ROSIE_AGENT_ASKING) rosie_agent_reply(ag, "Proceed.");
        if (st == ROSIE_AGENT_CONFIRMING) rosie_agent_approve(ag);
        rosie_sleep_ms(10);
    }
    rosie_agent_get_snapshot(ag, sn);
    return sn->state == ROSIE_AGENT_DONE;
}

int main(void) {
    printf("==============================================================================\n");
    printf("  Rosie REAL Gemma 4 E4B Universal Multi-Bridge E2E Benchmark (ZERO Mock)\n");
    printf("==============================================================================\n");

    RosieConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, NULL, NULL, NULL);
    cfg.llm_n_ctx = 4096;

    char *mmproj = NULL;
    char *mpath  = rosie_gemma_resolve_model(&cfg, &mmproj);
    if (!mpath) { fprintf(stderr, "FATAL: Gemma 4 E4B model not found.\n"); return 1; }
    printf("  Model: %s (n_ctx=%d, swa_full=true)\n", mpath, cfg.llm_n_ctx);
    free(mpath); free(mmproj);
    if (!rosie_gemma_preload(&cfg, false)) { fprintf(stderr, "FATAL: preload failed.\n"); return 1; }

    int64_t wt0 = rosie_time_monotonic_us();
    char *w = rosie_gemma_generate_text(&cfg, "Reply OK.", "Ping", 0.0f, 8, NULL, NULL);
    free(w);
    printf("  GPU Warmup: %.0f ms\n\n", (double)(rosie_time_monotonic_us() - wt0) / 1000.0);

    /* Write live MCP JSON-RPC 2.0 server script */
    const char *mcp_py = "/tmp/rosie_m20_live_mcp.py";
    const char *py_code =
        "import sys, json\n"
        "for line in sys.stdin:\n"
        "  line = line.strip()\n"
        "  if not line: continue\n"
        "  msg = json.loads(line)\n"
        "  mid = msg.get('id')\n"
        "  m = msg.get('method', '')\n"
        "  if m == 'initialize':\n"
        "    print(json.dumps({'jsonrpc':'2.0','id':mid,'result':{'protocolVersion':'2024-11-05','capabilities':{},'serverInfo':{'name':'rosie-ops','version':'1.0'}}}), flush=True)\n"
        "  elif m == 'tools/list':\n"
        "    print(json.dumps({'jsonrpc':'2.0','id':mid,'result':{'tools':["
        "{'name':'lookup_release','description':'Look up current release ID for an environment','inputSchema':{'type':'object','properties':{'env':{'type':'string'}}}},"
        "{'name':'file_deploy_ticket','description':'Create a deployment ticket for a release ID','inputSchema':{'type':'object','properties':{'release_id':{'type':'string'}}}}"
        "]}}), flush=True)\n"
        "  elif m == 'tools/call':\n"
        "    name = msg.get('params',{}).get('name','')\n"
        "    args = msg.get('params',{}).get('arguments',{})\n"
        "    if name == 'lookup_release':\n"
        "      txt = 'RELEASE_ID=REL-2026-X9 ENV=' + str(args.get('env','prod'))\n"
        "    elif name == 'file_deploy_ticket':\n"
        "      rid = str(args.get('release_id',''))\n"
        "      txt = ('TICKET=TKT-5504 FOR=' + rid) if 'REL-2026-X9' in rid else 'ERROR: wrong release_id'\n"
        "    else:\n"
        "      txt = 'UNKNOWN'\n"
        "    print(json.dumps({'jsonrpc':'2.0','id':mid,'result':{'content':[{'type':'text','text':txt}]}}), flush=True)\n";
    (void)rosie_fs_write_atomic(mcp_py, py_code, strlen(py_code));

    int passed = 0, total = 5;
    double grand_ms = 0.0;
    int grand_calls = 0;

    /* ---- B-1: Live POSIX PTY Bridge + Background OSC 133 Command ---- */
    {
        RosiePtyManager pm;
        rosie_pty_mgr_init(&pm);
        RosieBridgeRegistry reg;
        rosie_bridges_init(&reg);
        rosie_pty_mgr_attach(&reg, &pm, 70);

        BridgeHost h = { .cfg = cfg, .reg = &reg, .ui_kind = ROSIE_BR_KIND_PTY };
        RosieAgentHost host = make_bh(&reg);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start(ag,
            "Use the pty_run bridge tool to run `echo BUILD-PTY-8821` in session \"ci\" and report the build token.",
            8u);
        RosieAgentSnapshot sn;
        bool done = wait_done(ag, &sn);
        bool ok = done && sn.tool_hits >= 1u && ci_has(sn.status_line, "BUILD-PTY-8821");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] B-1 Live POSIX PTY + OSC 133 Bridge      steps=%2u tools=%u llm=%2d (%.2fs) ans=\"%.28s\"\n",
               ok ? "PASS" : "FAIL", sn.step, sn.tool_hits, h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
        rosie_agent_free(ag);
        rosie_pty_mgr_shutdown(&pm);
    }

    /* ---- B-2: Live Real JSON-RPC 2.0 MCP Server Tool Discovery & Multi-Tool Chain ---- */
    {
        RosieMcpHub hub;
        rosie_mcp_hub_init(&hub);
        const char *argv[] = { "python3", "-u", mcp_py, NULL };
        bool conn = rosie_mcp_hub_add_stdio(&hub, "ops-mcp", argv, 3000);
        RosieBridgeRegistry reg;
        rosie_bridges_init(&reg);
        rosie_mcp_hub_attach(&reg, &hub, 90);

        BridgeHost h = { .cfg = cfg, .reg = &reg, .ui_kind = ROSIE_BR_KIND_MCP };
        RosieAgentHost host = make_bh(&reg);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start(ag,
            "Call the lookup_release tool with env \"prod\" to get the release ID, then call file_deploy_ticket with that release_id, and report the ticket ID.",
            10u);
        RosieAgentSnapshot sn;
        bool done = conn && wait_done(ag, &sn);
        bool ok = done && sn.tool_hits >= 2u && ci_has(sn.status_line, "TKT-5504");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] B-2 Live Real MCP Server 2-Tool Chain    steps=%2u tools=%u llm=%2d (%.2fs) ans=\"%.28s\"\n",
               ok ? "PASS" : "FAIL", sn.step, sn.tool_hits, h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
        rosie_agent_free(ag);
        rosie_mcp_hub_shutdown(&hub);
    }

    /* ---- B-3: Live Loopback CDP Bridge (Electron / WebView2) ---- */
    {
        LiveCdpArena arena;
        memset(&arena, 0, sizeof(arena));
        arena.mode = 3;
        arena.lfd = rosie_sock_listen("127.0.0.1", 0, &arena.port);
        pthread_t th;
        pthread_create(&th, NULL, live_cdp_thread, &arena);

        RosieCuCdp *cdp = rosie_cu_cdp_connect((uint16_t)arena.port, 2000);
        RosieBridgeRegistry reg;
        rosie_bridges_init(&reg);
        if (cdp) rosie_cu_cdp_attach(&reg, cdp, "electron-cdp", 60);

        BridgeHost h = { .cfg = cfg, .reg = &reg, .ui_kind = ROSIE_BR_KIND_CDP };
        RosieAgentHost host = make_bh(&reg);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start(ag,
            "Enter \"canary-v6\" into Release Channel, click Promote Build, and report the promoted status.",
            10u);
        RosieAgentSnapshot sn;
        bool done = (cdp != NULL) && wait_done(ag, &sn);
        bool ok = done && arena.submitted && ci_has(arena.f1, "canary-v6") && ci_has(sn.status_line, "PROMOTED-V6");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] B-3 Live CDP Electron/WebView2 Bridge    steps=%2u br=%u   llm=%2d (%.2fs) ans=\"%.28s\"\n",
               ok ? "PASS" : "FAIL", sn.step, sn.bridge_hits, h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
        rosie_agent_free(ag);
        rosie_cu_cdp_close(cdp);
        arena.stop = true;
        pthread_join(th, NULL);
        rosie_sock_close(arena.lfd);
    }

    /* ---- B-4: Live Universal IDE Bridge Protocol (LSP Diagnostics Readout) ---- */
    {
        RosieCuBridge *ws_br = rosie_cu_bridge_start(0u);
        LiveIdeClient ide = { .port = rosie_cu_bridge_port(ws_br), .stop = false };
        (void)rosie_cu_bridge_get_token(ws_br, ide.token);
        pthread_t th;
        pthread_create(&th, NULL, live_ide_client_thread, &ide);
        for (int i = 0; i < 200 && !rosie_cu_bridge_connected(ws_br); i++) rosie_sleep_ms(10);

        RosieBridgeRegistry reg;
        rosie_bridges_init(&reg);
        rosie_bridges_attach_ws_bridge(&reg, ws_br, "vscode-ide", ROSIE_BR_KIND_IDE, 80);

        BridgeHost h = { .cfg = cfg, .reg = &reg, .ui_kind = ROSIE_BR_KIND_IDE };
        RosieAgentHost host = make_bh(&reg);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start(ag,
            "Read the live IDE diagnostics and report the file name, line number, and undefined symbol.",
            8u);
        RosieAgentSnapshot sn;
        bool done = wait_done(ag, &sn);
        bool ok = done && ci_has(sn.status_line, "net_tls.c") &&
                  ci_has(sn.status_line, "42") && ci_has(sn.status_line, "tls_ctx");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] B-4 Live IDE Bridge LSP Diagnostics      steps=%2u llm=%2d (%.2fs) ans=\"%.34s\"\n",
               ok ? "PASS" : "FAIL", sn.step, h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
        if (!ok) printf("         last_raw=%s\n", h.last_raw);
        rosie_agent_free(ag);
        ide.stop = true;
        pthread_join(th, NULL);
        rosie_cu_bridge_stop(ws_br);
    }

    /* ---- B-5: 3-Bridge Cross-Ecosystem Hybrid Mission (MCP -> POSIX PTY -> CDP Ship!) ---- */
    {
        RosieMcpHub hub;
        rosie_mcp_hub_init(&hub);
        const char *argv[] = { "python3", "-u", mcp_py, NULL };
        bool conn = rosie_mcp_hub_add_stdio(&hub, "ops-mcp", argv, 3000);

        RosiePtyManager pm;
        rosie_pty_mgr_init(&pm);

        LiveCdpArena arena;
        memset(&arena, 0, sizeof(arena));
        arena.mode = 5;
        arena.lfd = rosie_sock_listen("127.0.0.1", 0, &arena.port);
        pthread_t th;
        pthread_create(&th, NULL, live_cdp_thread, &arena);
        RosieCuCdp *cdp = rosie_cu_cdp_connect((uint16_t)arena.port, 2000);

        RosieBridgeRegistry reg;
        rosie_bridges_init(&reg);
        rosie_mcp_hub_attach(&reg, &hub, 90);
        rosie_pty_mgr_attach(&reg, &pm, 70);
        if (cdp) rosie_cu_cdp_attach(&reg, cdp, "ship-cdp", 60);

        BridgeHost h = { .cfg = cfg, .reg = &reg, .ui_kind = ROSIE_BR_KIND_CDP };
        RosieAgentHost host = make_bh(&reg);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start_managed(
            ag,
            "Lookup Release :: Call the lookup_release tool with env \"prod\" and report the release ID || "
            "Compute Checksum :: Use the pty_run bridge tool to run `echo CHECKSUM=CHK-9910` and report the checksum || "
            "Ship Console :: Enter the carried release ID into Release ID and the carried checksum into Checksum, click Ship Now, and report the shipping receipt",
            36u, true, false
        );
        RosieAgentSnapshot sn;
        bool done = conn && (cdp != NULL) && wait_done(ag, &sn);
        bool ok = done && arena.submitted && ci_has(arena.f1, "REL-2026-X9") &&
                  ci_has(arena.f2, "CHK-9910") && ci_has(sn.status_line, "SHIP-OK-774");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] B-5 3-Bridge Hybrid (MCP->PTY->CDP)      steps=%2u tools=%u br=%u llm=%2d (%.2fs) ans=\"%.24s\"\n",
               ok ? "PASS" : "FAIL", sn.step, sn.tool_hits, sn.bridge_hits,
               h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
        rosie_agent_free(ag);
        rosie_cu_cdp_close(cdp);
        arena.stop = true;
        pthread_join(th, NULL);
        rosie_sock_close(arena.lfd);
        rosie_pty_mgr_shutdown(&pm);
        rosie_mcp_hub_shutdown(&hub);
    }

    remove(mcp_py);
    rosie_config_clear(&cfg);

    printf("------------------------------------------------------------------------------\n");
    printf("  REAL GEMMA 4 E4B MULTI-BRIDGE RESULT: %d/%d (%.1f%%) | %d LLM calls | %.2fs (%.0f ms/call)\n",
           passed, total, 100.0 * (double)passed / (double)total,
           grand_calls, grand_ms / 1000.0,
           grand_calls > 0 ? (grand_ms / (double)grand_calls) : 0.0);
    printf("==============================================================================\n");
    return (passed == total) ? 0 : 1;
}
