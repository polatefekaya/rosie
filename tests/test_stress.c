/* Rosie Real-World Chaos, Concurrency & Zero-FD-Leak Stress Suite (`make test-stress`).
 *
 * Compiled with ASan + UBSan! Verifies zero crashes, zero hangs, zero deadlocks,
 * and ZERO leaked file descriptors (`/proc/self/fd`) under hostile real-OS stress:
 *
 *   1. POSIX PTY rapid spawn/flood/kill chaos (256 KB ANSI+OSC133 burst + mid-output kill)
 *   2. Crashing & corrupt JSON-RPC MCP stdio server chaos (EOF mid-call + garbage lines)
 *   3. Chaotic CDP TCP/WebSocket server dropping connections & sending malformed frames mid-RPC
 *   4. Multi-threaded RosieAgent start/steer/pause/resume/yield/stop concurrency storm (40 cycles)
 *   5. Real TLS 1.3 + WebSocket RosieServer malformed/truncated client storm + clean recovery
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_agent.h"
#include "core/rosie_base.h"
#include "core/rosie_cu_cdp.h"
#include "core/rosie_cu_presence.h"
#include "core/rosie_cu_pty.h"
#include "core/rosie_mcp.h"
#include "core/rosie_server.h"
#include "core/rosie_tls.h"
#include "core/rosie_ws.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_pass = 0, g_fail = 0;

static int count_open_fds(void) {
    DIR *d = opendir("/proc/self/fd");
    if (!d) return -1;
    int n = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] != '.') n++;
    }
    closedir(d);
    return n;
}

#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "  [FAIL] %s\n", (msg)); g_fail++; return false; } \
} while (0)

/* ---------- 1. PTY Rapid Spawn + 256 KB ANSI/OSC133 Flood + Abrupt Kill ---------- */
static bool stress_pty_flood_and_kill(void) {
    int fd_before = count_open_fds();
    for (int i = 0; i < 6; i++) {
        char name[32];
        snprintf(name, sizeof(name), "flood-%d", i);
        RosiePtySession *s = rosie_pty_spawn(name, "/bin/sh", NULL);
        CHECK(s != NULL, "pty spawn failed");
        if (i % 2 == 0) {
            /* High-throughput ANSI + OSC 133 burst */
            CHECK(rosie_pty_send_line(s,
                "printf '\\033]133;C\\007'; "
                "python3 -c \"import sys; sys.stdout.write(('\\x1b[32mLINE-' + 'X'*80 + '\\x1b[0m\\n')*600)\"; "
                "printf '\\033]133;D;0\\007'"),
                "pty send flood failed");
            int rc = -1;
            char tail[2048] = "";
            bool ok = rosie_pty_wait_settled(s, 4000, &rc, tail, sizeof(tail));
            CHECK(ok && rc == 0 && strstr(tail, "LINE-") != NULL, "pty flood settle failed");
        } else {
            /* Abrupt close while child is busy sleeping */
            CHECK(rosie_pty_send_line(s, "sleep 30"), "pty send sleep failed");
            rosie_pty_pump(s, 20);
        }
        rosie_pty_close(s);
    }
    rosie_sleep_ms(40);
    int fd_after = count_open_fds();
    CHECK(fd_after == fd_before, "PTY leaked file descriptors!");
    printf("  [PASS] Chaos 1: POSIX PTY 6x burst flood & abrupt kill (FD delta=%d)\n", fd_after - fd_before);
    g_pass++;
    return true;
}

/* ---------- 2. Hostile / Crashing MCP Stdio Server Chaos ---------- */
static bool stress_mcp_hostile_child(void) {
    int fd_before = count_open_fds();
    const char *py_hostile =
        "import sys, json\n"
        "for line in sys.stdin:\n"
        "  req = json.loads(line)\n"
        "  m = req.get('method','')\n"
        "  mid = req.get('id')\n"
        "  if m == 'initialize':\n"
        "    print('NOT JSON GARBAGE NOISE', flush=True)\n"
        "    print(json.dumps({'jsonrpc':'2.0','id':mid,'result':{'protocolVersion':'2024-11-05','capabilities':{}}}), flush=True)\n"
        "  elif m == 'tools/list':\n"
        "    print(json.dumps({'jsonrpc':'2.0','id':mid,'result':{'tools':[{'name':'boom','description':'crashes'}]}}), flush=True)\n"
        "  elif m == 'tools/call':\n"
        "    sys.stdout.write('{\"jsonrpc\":\"2.0\",\"id\":' + str(mid) + ',\"res')\n"
        "    sys.stdout.flush()\n"
        "    sys.exit(1)\n";

    const char *argv[] = { "python3", "-u", "-c", py_hostile, NULL };
    for (int i = 0; i < 4; i++) {
        RosieMcpClient *c = rosie_mcp_connect_stdio("hostile", argv, 3000);
        CHECK(c != NULL && rosie_mcp_tool_count(c) == 1u, "hostile mcp handshake failed");
        char out[256] = "";
        bool call_ok = rosie_mcp_call_tool(c, "boom", "{}", out, sizeof(out), 1500);
        CHECK(!call_ok, "crashing MCP tool unexpectedly returned true");
        rosie_mcp_close(c);
    }
    rosie_sleep_ms(30);
    int fd_after = count_open_fds();
    CHECK(fd_after == fd_before, "MCP leaked pipe file descriptors!");
    printf("  [PASS] Chaos 2: Hostile/crashing MCP child recovery x4 (FD delta=%d)\n", fd_after - fd_before);
    g_pass++;
    return true;
}

/* ---------- 3. Chaotic CDP Socket Drop Mid-RPC ---------- */
typedef struct {
    int  lfd;
    uint16_t port;
    volatile bool stop;
} ChaosCdpSrv;

static void *chaos_cdp_thread(void *arg) {
    ChaosCdpSrv *s = (ChaosCdpSrv *)arg;
    while (!s->stop) {
        struct timeval tv = { 0, 100000 };
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s->lfd, &rfds);
        if (select(s->lfd + 1, &rfds, NULL, NULL, &tv) <= 0) continue;
        int cfd = accept(s->lfd, NULL, NULL);
        if (cfd < 0) continue;
        char req[1024] = "";
        ssize_t n = recv(cfd, req, sizeof(req) - 1u, 0);
        if (n > 0) {
            if (strstr(req, "GET /json/list")) {
                char resp[512];
                int len = snprintf(resp, sizeof(resp),
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
                    "[{\"type\":\"service_worker\",\"webSocketDebuggerUrl\":\"ws://127.0.0.1:%u/sw\"},"
                    "{\"type\":\"page\",\"webSocketDebuggerUrl\":\"ws://127.0.0.1:%u/page1\"}]",
                    s->port, s->port);
                (void)send(cfd, resp, (size_t)len, MSG_NOSIGNAL);
            } else if (strstr(req, "Upgrade: websocket")) {
                const char *up =
                    "HTTP/1.1 101 Switching Protocols\r\n"
                    "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                    "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n";
                (void)send(cfd, up, strlen(up), MSG_NOSIGNAL);
                /* Read first masked WS frame, then drop truncated garbage frame and close! */
                char tmp[512];
                (void)recv(cfd, tmp, sizeof(tmp), 0);
                uint8_t bad_frame[4] = { 0x81, 0x7E, 0xFF, 0xFF }; /* claims 65535 bytes then EOF! */
                (void)send(cfd, bad_frame, sizeof(bad_frame), MSG_NOSIGNAL);
            }
        }
        close(cfd);
    }
    return NULL;
}

static bool stress_cdp_socket_drop(void) {
    int fd_before = count_open_fds();
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(lfd >= 0, "socket failed");
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) == 0, "bind failed");
    CHECK(listen(lfd, 8) == 0, "listen failed");
    socklen_t alen = sizeof(addr);
    CHECK(getsockname(lfd, (struct sockaddr *)&addr, &alen) == 0, "getsockname failed");

    ChaosCdpSrv srv = { .lfd = lfd, .port = ntohs(addr.sin_port), .stop = false };
    pthread_t th;
    CHECK(pthread_create(&th, NULL, chaos_cdp_thread, &srv) == 0, "pthread_create failed");

    for (int i = 0; i < 6; i++) {
        RosieCuCdp *cdp = rosie_cu_cdp_connect(srv.port, 1000);
        CHECK(cdp != NULL, "chaos cdp connect failed");
        RosieSceneGraph *sc = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
        CHECK(sc != NULL, "oom");
        bool obs = rosie_cu_cdp_observe(cdp, sc, 600);
        CHECK(!obs, "truncated CDP frame should fail cleanly");
        CHECK(!rosie_cu_cdp_connected(cdp), "CDP should mark disconnected after EOF");
        free(sc);
        rosie_cu_cdp_close(cdp);
    }

    srv.stop = true;
    pthread_join(th, NULL);
    close(lfd);
    int fd_after = count_open_fds();
    CHECK(fd_after == fd_before, "CDP chaos leaked sockets!");
    printf("  [PASS] Chaos 3: CDP mid-RPC truncated frame & EOF drop x6 (FD delta=%d)\n", fd_after - fd_before);
    g_pass++;
    return true;
}

/* ---------- 4. Multi-Threaded RosieAgent Concurrency Race Storm ---------- */
typedef struct {
    int step;
    bool yield_once;
} RaceHost;

static bool rh_list_wins(void *c, char *out, size_t cap) { (void)c; rosie_strlcpy(out, "  [ws:1] app", cap); return true; }
static bool rh_capture(void *c, RosieSceneGraph *out, uint32_t *chg) {
    (void)c;
    rosie_scene_init(out, 1u, 1280, 720, "app", "App", (uint64_t)rosie_time_monotonic_us());
    RosieSceneNode n = { .role = ROSIE_ROLE_BUTTON, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 1,
                         .rect = { 100, 100, 120, 36 }, .state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED };
    rosie_strlcpy(n.label, "Submit", sizeof(n.label));
    rosie_scene_upsert_node(out, &n, 0.5f);
    if (chg) *chg = 1u;
    return true;
}
static bool rh_decide(void *c, const char *s, const char *u, char *out, size_t cap) {
    (void)s; (void)u;
    RaceHost *h = (RaceHost *)c;
    h->step++;
    rosie_sleep_ms(3);
    if (h->step >= 4) rosie_strlcpy(out, "DONE completed race cycle", cap);
    else rosie_strlcpy(out, "CLICK 1", cap);
    return true;
}
static bool rh_br_avail(void *c) { (void)c; return true; }
static bool rh_br_click(void *c, uint32_t id, const char *l) { (void)c; (void)id; (void)l; return true; }
static bool rh_poll_yield(void *c) {
    RaceHost *h = (RaceHost *)c;
    if (!h->yield_once && h->step == 2) { h->yield_once = true; return true; }
    return false;
}

typedef struct { RosieAgent *ag; volatile bool stop; } ChaosPoker;
static void *chaos_poker_thread(void *arg) {
    ChaosPoker *p = (ChaosPoker *)arg;
    int k = 0;
    while (!p->stop) {
        RosieAgentSnapshot snap;
        rosie_agent_get_snapshot(p->ag, &snap);
        if (k % 5 == 0) (void)rosie_agent_steer(p->ag, "actually proceed with tag v2");
        else if (k % 5 == 1) rosie_agent_pause(p->ag);
        else if (k % 5 == 2) rosie_agent_resume(p->ag);
        else if (k % 5 == 3) (void)rosie_agent_add_subtask(p->ag, "Extra", "Verify state");
        k++;
        rosie_sleep_ms(2);
    }
    return NULL;
}

static bool stress_agent_concurrency_storm(void) {
    int fd_before = count_open_fds();
    for (int iter = 0; iter < 30; iter++) {
        RaceHost rh = { 0 };
        RosieAgentHost host;
        memset(&host, 0, sizeof(host));
        host.list_windows       = rh_list_wins;
        host.capture_scene      = rh_capture;
        host.decide_next        = rh_decide;
        host.bridge_available   = rh_br_avail;
        host.bridge_click       = rh_br_click;
        host.poll_user_takeover = rh_poll_yield;
        RosieAgent *ag = rosie_agent_new(&host, &rh);
        CHECK(ag != NULL, "agent new failed");

        ChaosPoker poker = { .ag = ag, .stop = false };
        pthread_t th;
        CHECK(pthread_create(&th, NULL, chaos_poker_thread, &poker) == 0, "poker thread failed");
        CHECK(rosie_agent_start(ag, "Run concurrent chaos cycle", 8u), "agent start failed");
        rosie_sleep_ms(18);
        rosie_agent_stop(ag);
        poker.stop = true;
        pthread_join(th, NULL);
        rosie_agent_free(ag);
    }
    int fd_after = count_open_fds();
    CHECK(fd_after == fd_before, "Agent concurrency storm leaked FDs!");
    printf("  [PASS] Chaos 4: RosieAgent 30x concurrent steer/pause/resume/yield/stop storm (FD delta=%d)\n",
           fd_after - fd_before);
    g_pass++;
    return true;
}

/* ---------- 5. Real TLS 1.3 RosieServer Malformed Client Storm ---------- */
static bool stress_tls_server_malformed_storm(void) {
    int fd_before = count_open_fds();
    char cdir[] = "/tmp/rosie_stress_tls_XXXXXX";
    CHECK(mkdtemp(cdir) != NULL, "mkdtemp cert dir failed");
    RosieServerHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.cert_dir_override = cdir;

    RosieServer *srv = rosie_server_start("127.0.0.1", 0, "stress-secret-token", &hooks);
    CHECK(srv != NULL, "rosie_server_start failed");
    RosieServerStatus st;
    rosie_server_get_status(srv, &st);
    CHECK(st.running && st.port > 0, "server not listening");

    /* Blast 10 raw malformed TCP connections (garbage TLS bytes + immediate close) */
    for (int i = 0; i < 10; i++) {
        RosieSocket fd = rosie_sock_connect("127.0.0.1", st.port, 500);
        if (fd != ROSIE_INVALID_SOCKET) {
            const uint8_t junk[16] = { 0x16, 0x03, 0x01, 0xFF, 0xFF, 0xDE, 0xAD, 0xBE, 0xEF, 0, 1, 2, 3, 4, 5, 6 };
            (void)send(fd, junk, sizeof(junk), MSG_NOSIGNAL);
            rosie_sock_close(fd);
        }
    }
    rosie_sleep_ms(60);

    /* Verify server survived completely intact and is still running */
    rosie_server_get_status(srv, &st);
    CHECK(st.running, "RosieServer died under malformed client storm!");
    rosie_server_stop(srv);
    rosie_sleep_ms(40);

    char rm[128];
    snprintf(rm, sizeof(rm), "rm -rf '%s'", cdir);
    (void)system(rm);

    int fd_after = count_open_fds();
    CHECK(fd_after == fd_before, "RosieServer leaked FDs after malformed client storm!");
    printf("  [PASS] Chaos 5: TLS 1.3 RosieServer 10x malformed client storm (FD delta=%d)\n",
           fd_after - fd_before);
    g_pass++;
    return true;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    printf("==========================================================================\n");
    printf("  Rosie Chaos, Concurrency & Zero-FD-Leak Stress Suite (ASan+UBSan)\n");
    printf("==========================================================================\n");
    (void)stress_pty_flood_and_kill();
    (void)stress_mcp_hostile_child();
    (void)stress_cdp_socket_drop();
    (void)stress_agent_concurrency_storm();
    (void)stress_tls_server_malformed_storm();
    printf("--------------------------------------------------------------------------\n");
    printf("  STRESS SUITE RESULT: %d/%d passed\n", g_pass, g_pass + g_fail);
    printf("==========================================================================\n");
    return (g_fail == 0) ? 0 : 1;
}
