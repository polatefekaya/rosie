/* Rosie REAL Gemma 4 E4B Hierarchical Multi-Phase Marathon Benchmark (`make cu-marathon`).
 *
 * ZERO mock LLM decisions! Every single mission split, phase plan, and execution step is
 * generated live by local Gemma 4 E4B GGUF on GPU via `llama.cpp`, testing `RosieTaskQueue`
 * across 5 demanding 14-to-28-step multi-phase marathons:
 *
 *   M-1: Automatic LLM Mission Split + Cross-Domain Ad-Hijack Drift + 3-App Incident -> Canary
 *   M-2: 4-Phase Cross-App Commerce & Support Chain (Shell Coupon -> Store -> Support Ticket)
 *   M-3: Live Checkpoint Mode -> Simulated Daemon Crash/Restart -> Disk Resume -> Skip P2 -> Carry Facts
 *   M-4: 5-Phase DevOps Marathon (Workspace -> Shell SHA -> Term Tests -> Docs Env -> Staging Deploy)
 *   M-5: Transient Failure Auto-Retry + Dynamic Mid-Flight Sub-Task Append (Live Queue Extension)
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_agent.h"
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_cu_bridge.h"
#include "core/rosie_cu_queue.h"
#include "core/rosie_gemma_ctx.h"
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

static bool ws_raw_send(RosieSocket fd, const uint8_t *buf, size_t len) {
    size_t sent = 0u;
    while (sent < len) {
        ssize_t rc = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (rc <= 0) return false;
        sent += (size_t)rc;
    }
    return true;
}

static void extract_json_val(const char *json, const char *pat, char *out, size_t cap) {
    out[0] = '\0';
    const char *p = strstr(json, pat);
    if (!p) return;
    p += strlen(pat);
    size_t k = 0u;
    while (p[k] && p[k] != '"' && k + 1u < cap) {
        if (p[k] == '\\' && p[k + 1]) p++;
        out[k] = p[k];
        k++;
    }
    out[k] = '\0';
}

/* ---------- Live Multi-App Bridge v2 Browser Arena ---------- */

typedef struct {
    uint16_t      port;
    volatile bool stop;
    int           scenario;
    int           site;        /* 0..3 different web apps per marathon */
    char          url[192];
    char          prev_url[192];
    char          f1[128];
    char          f2[128];
    char          s2_f1[128];
    char          s2_f2[128];
    bool          foc1;
    bool          foc2;
    bool          cookie_ok;
    bool          hijacked_once;
    bool          back_used;
    bool          inc_filed;
    bool          canary_launched;
    bool          order_placed;
    bool          ticket_filed;
    bool          token_verified;
    bool          staging_deployed;
    int           m5_clicks;
    bool          m5_reloaded;
    bool          m5_audited;
} MarathonBrowser;

static void *marathon_browser_thread(void *arg) {
    MarathonBrowser *be = (MarathonBrowser *)arg;
    RosieSocket fd = rosie_sock_connect("127.0.0.1", (int)be->port, 2000);
    if (fd == ROSIE_INVALID_SOCKET) return NULL;

    const char *hs =
        "GET /bridge HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    if (!ws_raw_send(fd, (const uint8_t *)hs, strlen(hs))) { rosie_sock_close(fd); return NULL; }

    char rbuf[1024];
    size_t rlen = 0u;
    char *hend = NULL;
    while (!hend && rlen < sizeof(rbuf) - 1u) {
        if (!rosie_sock_wait_io(fd, true, false, 1500)) break;
        ssize_t n = recv(fd, rbuf + rlen, sizeof(rbuf) - 1u - rlen, 0);
        if (n <= 0) break;
        rlen += (size_t)n;
        rbuf[rlen] = '\0';
        hend = strstr(rbuf, "\r\n\r\n");
    }
    if (!hend || !strstr(rbuf, "101")) { rosie_sock_close(fd); return NULL; }

    RosieWsReader r;
    rosie_ws_reader_init(&r, false);
    r.allow_text = true;
    size_t hbytes = (size_t)(hend - rbuf) + 4u;
    if (rlen > hbytes) rosie_ws_reader_push(&r, (const uint8_t *)(rbuf + hbytes), rlen - hbytes);

    while (!be->stop) {
        RosieWsEvent ev = rosie_ws_reader_next(&r);
        if (ev == ROSIE_WS_MSG_NONE) {
            if (!rosie_sock_wait_io(fd, true, false, 20)) continue;
            uint8_t tmp[2048];
            ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
            if (n <= 0) break;
            rosie_ws_reader_push(&r, tmp, (size_t)n);
            continue;
        }
        if (ev != ROSIE_WS_MSG_TEXT) {
            if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) break;
            continue;
        }

        char req[2048];
        size_t cp = r.msg_len < sizeof(req) - 1u ? r.msg_len : sizeof(req) - 1u;
        memcpy(req, r.msg_buf, cp);
        req[cp] = '\0';

        int rid = 0;
        const char *idp = strstr(req, "\"id\":");
        if (idp) rid = atoi(idp + 5);

        char resp[2800] = "";
        if (strstr(req, "\"op\":\"observe\"")) {
            if (be->scenario == 1) {
                if (strstr(be->url, "ads.promo.local")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Sponsored Deal\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":[{\"id\":199,\"role\":\"button\",\"label\":\"Claim Ad\",\"value\":\"\",\"x\":200,\"y\":200,\"w\":140,\"h\":36,\"focused\":false,\"editable\":false}]}",
                        rid, be->url);
                } else if (strstr(be->url, "incidents.local/new")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Incident Portal\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":%s,\"elements\":["
                        "{\"id\":101,\"role\":\"input\",\"label\":\"Service ID\",\"value\":\"%s\",\"x\":240,\"y\":140,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":102,\"role\":\"input\",\"label\":\"Error Code\",\"value\":\"%s\",\"x\":240,\"y\":200,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":103,\"role\":\"button\",\"label\":\"Quick File\",\"value\":\"\",\"x\":240,\"y\":260,\"w\":160,\"h\":36,\"focused\":false,\"editable\":false},"
                        "{\"id\":104,\"role\":\"button\",\"label\":\"File Incident\",\"value\":\"\",\"x\":420,\"y\":260,\"w\":160,\"h\":36,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, (be->foc1 || be->foc2) ? "true" : "false",
                        be->f1, be->foc1 ? "true" : "false", be->f2, be->foc2 ? "true" : "false");
                } else if (strstr(be->url, "incidents.local/filed")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Incident Filed\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":[{\"id\":111,\"role\":\"text\",\"label\":\"Filed INC-402 for %s (%s)\",\"value\":\"\",\"x\":120,\"y\":160,\"w\":500,\"h\":36,\"focused\":false,\"editable\":false}]}",
                        rid, be->url, be->f1, be->f2);
                } else if (strstr(be->url, "deploy.local/canary")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Canary Deploy\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":%s,\"elements\":["
                        "{\"id\":121,\"role\":\"input\",\"label\":\"Service\",\"value\":\"%s\",\"x\":240,\"y\":140,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":122,\"role\":\"input\",\"label\":\"Version\",\"value\":\"%s\",\"x\":240,\"y\":200,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":123,\"role\":\"button\",\"label\":\"Launch Canary\",\"value\":\"\",\"x\":240,\"y\":260,\"w\":180,\"h\":36,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, (be->foc1 || be->foc2) ? "true" : "false",
                        be->s2_f1, be->foc1 ? "true" : "false", be->s2_f2, be->foc2 ? "true" : "false");
                } else {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Canary Live\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":[{\"id\":131,\"role\":\"text\",\"label\":\"Canary %s %s Live\",\"value\":\"\",\"x\":120,\"y\":160,\"w\":480,\"h\":36,\"focused\":false,\"editable\":false}]}",
                        rid, be->url, be->s2_f1, be->s2_f2);
                }
            } else if (be->scenario == 2) {
                if (strstr(be->url, "store.local/home") && !be->cookie_ok) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Store Cookies\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":[{\"id\":201,\"role\":\"button\",\"label\":\"Accept Cookies\",\"value\":\"\",\"x\":400,\"y\":420,\"w\":180,\"h\":38,\"focused\":false,\"editable\":false}]}",
                        rid, be->url);
                } else if (strstr(be->url, "store.local/home") || strstr(be->url, "store.local/checkout")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Store Checkout\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":%s,\"elements\":["
                        "{\"id\":211,\"role\":\"input\",\"label\":\"Email\",\"value\":\"%s\",\"x\":240,\"y\":140,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":212,\"role\":\"input\",\"label\":\"Coupon Code\",\"value\":\"%s\",\"x\":240,\"y\":200,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":213,\"role\":\"button\",\"label\":\"Complete Order\",\"value\":\"\",\"x\":240,\"y\":260,\"w\":180,\"h\":38,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, (be->foc1 || be->foc2) ? "true" : "false",
                        be->f1, be->foc1 ? "true" : "false", be->f2, be->foc2 ? "true" : "false");
                } else if (strstr(be->url, "store.local/receipt")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Order Receipt\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":[{\"id\":221,\"role\":\"text\",\"label\":\"Order ORD-6182 Confirmed (%s)\",\"value\":\"\",\"x\":120,\"y\":160,\"w\":480,\"h\":36,\"focused\":false,\"editable\":false}]}",
                        rid, be->url, be->f2);
                } else if (strstr(be->url, "support.local/ticket")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Support Ticket\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":%s,\"elements\":["
                        "{\"id\":231,\"role\":\"input\",\"label\":\"Order ID\",\"value\":\"%s\",\"x\":240,\"y\":140,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":232,\"role\":\"input\",\"label\":\"Coupon\",\"value\":\"%s\",\"x\":240,\"y\":200,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":233,\"role\":\"button\",\"label\":\"Submit Ticket\",\"value\":\"\",\"x\":240,\"y\":260,\"w\":180,\"h\":38,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, (be->foc1 || be->foc2) ? "true" : "false",
                        be->s2_f1, be->foc1 ? "true" : "false", be->s2_f2, be->foc2 ? "true" : "false");
                } else {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Ticket Created\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":[{\"id\":241,\"role\":\"text\",\"label\":\"Support Ticket SUP-881 for %s (%s)\",\"value\":\"\",\"x\":120,\"y\":160,\"w\":500,\"h\":36,\"focused\":false,\"editable\":false}]}",
                        rid, be->url, be->s2_f1, be->s2_f2);
                }
            } else if (be->scenario == 3) {
                if (strstr(be->url, "verify.local/check")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Token Verify\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":%s,\"elements\":["
                        "{\"id\":301,\"role\":\"input\",\"label\":\"Access Token\",\"value\":\"%s\",\"x\":240,\"y\":160,\"w\":320,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":302,\"role\":\"button\",\"label\":\"Verify Token\",\"value\":\"\",\"x\":240,\"y\":220,\"w\":180,\"h\":38,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, be->foc1 ? "true" : "false", be->f1, be->foc1 ? "true" : "false");
                } else {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Verified\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":[{\"id\":311,\"role\":\"text\",\"label\":\"VERIFIED-%s\",\"value\":\"\",\"x\":120,\"y\":160,\"w\":420,\"h\":36,\"focused\":false,\"editable\":false}]}",
                        rid, be->url, be->f1);
                }
            } else if (be->scenario == 4) {
                if (strstr(be->url, "docs.local/env")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Staging Docs\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":[{\"id\":401,\"role\":\"text\",\"label\":\"Target Cluster: ENV-EU-WEST\",\"value\":\"\",\"x\":120,\"y\":160,\"w\":420,\"h\":36,\"focused\":false,\"editable\":false}]}",
                        rid, be->url);
                } else if (strstr(be->url, "staging.local/deploy")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Staging Deploy\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":%s,\"elements\":["
                        "{\"id\":411,\"role\":\"input\",\"label\":\"Commit SHA\",\"value\":\"%s\",\"x\":240,\"y\":140,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":412,\"role\":\"input\",\"label\":\"Cluster Env\",\"value\":\"%s\",\"x\":240,\"y\":200,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":413,\"role\":\"button\",\"label\":\"Deploy Staging\",\"value\":\"\",\"x\":240,\"y\":260,\"w\":180,\"h\":38,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, (be->foc1 || be->foc2) ? "true" : "false",
                        be->f1, be->foc1 ? "true" : "false", be->f2, be->foc2 ? "true" : "false");
                } else {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Staging Live\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":[{\"id\":421,\"role\":\"text\",\"label\":\"Deployed %s to %s\",\"value\":\"\",\"x\":120,\"y\":160,\"w\":480,\"h\":36,\"focused\":false,\"editable\":false}]}",
                        rid, be->url, be->f1, be->f2);
                }
            } else if (be->scenario == 5) {
                if (strstr(be->url, "ops.local/panel")) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Ops Panel\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":501,\"role\":\"button\",\"label\":\"Reload Cache\",\"value\":\"\",\"x\":240,\"y\":160,\"w\":180,\"h\":38,\"focused\":false,\"editable\":false},"
                        "{\"id\":502,\"role\":\"button\",\"label\":\"Run Audit\",\"value\":\"\",\"x\":240,\"y\":220,\"w\":180,\"h\":38,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url);
                } else {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Ops Result\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":[{\"id\":511,\"role\":\"text\",\"label\":\"%s\",\"value\":\"\",\"x\":120,\"y\":160,\"w\":420,\"h\":36,\"focused\":false,\"editable\":false}]}",
                        rid, be->url, be->m5_audited ? "Audit OK: AUD-2026" : "Cache Reloaded");
                }
            }
        } else if (strstr(req, "\"op\":\"click\"")) {
            int eid = 0;
            const char *ep = strstr(req, "\"elem\":");
            if (ep) eid = atoi(ep + 7);
            if (be->scenario == 1) {
                if (eid == 101 || eid == 121) { be->foc1 = true; be->foc2 = false; }
                else if (eid == 102 || eid == 122) { be->foc1 = false; be->foc2 = true; }
                else if (eid == 103 && !be->hijacked_once) {
                    be->hijacked_once = true;
                    rosie_strlcpy(be->prev_url, be->url, sizeof(be->prev_url));
                    rosie_strlcpy(be->url, "https://ads.promo.local/deal", sizeof(be->url));
                } else if (eid == 104 || eid == 103) {
                    be->inc_filed = true;
                    rosie_strlcpy(be->url, "https://incidents.local/filed", sizeof(be->url));
                } else if (eid == 123) {
                    be->canary_launched = true;
                    rosie_strlcpy(be->url, "https://deploy.local/live", sizeof(be->url));
                }
            } else if (be->scenario == 2) {
                if (eid == 201) { be->cookie_ok = true; rosie_strlcpy(be->url, "https://store.local/checkout", sizeof(be->url)); }
                else if (eid == 211 || eid == 231) { be->foc1 = true; be->foc2 = false; }
                else if (eid == 212 || eid == 232) { be->foc1 = false; be->foc2 = true; }
                else if (eid == 213) { be->order_placed = true; rosie_strlcpy(be->url, "https://store.local/receipt", sizeof(be->url)); }
                else if (eid == 233) { be->ticket_filed = true; rosie_strlcpy(be->url, "https://support.local/created", sizeof(be->url)); }
            } else if (be->scenario == 3) {
                if (eid == 301) be->foc1 = true;
                else if (eid == 302) { be->token_verified = true; rosie_strlcpy(be->url, "https://verify.local/ok", sizeof(be->url)); }
            } else if (be->scenario == 4) {
                if (eid == 411) { be->foc1 = true; be->foc2 = false; }
                else if (eid == 412) { be->foc1 = false; be->foc2 = true; }
                else if (eid == 413) { be->staging_deployed = true; rosie_strlcpy(be->url, "https://staging.local/live", sizeof(be->url)); }
            } else if (be->scenario == 5) {
                if (eid == 501) {
                    be->m5_clicks++;
                    if (be->m5_clicks >= 2) {
                        /* Succeeds cleanly on retry / 2nd attempt! */
                        be->m5_reloaded = true;
                        rosie_strlcpy(be->url, "https://ops.local/reloaded", sizeof(be->url));
                    }
                } else if (eid == 502) {
                    be->m5_audited = true;
                    rosie_strlcpy(be->url, "https://ops.local/audited", sizeof(be->url));
                }
            }
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"active_editable\":%s}",
                     rid, (be->foc1 || be->foc2) ? "true" : "false");
        } else if (strstr(req, "\"op\":\"type\"")) {
            char val[128] = "";
            extract_json_val(req, "\"text\":\"", val, sizeof(val));
            int eid = 0;
            const char *ep = strstr(req, "\"elem\":");
            if (ep) eid = atoi(ep + 7);
            if (eid == 101 || eid == 211 || eid == 301 || eid == 411) {
                rosie_strlcpy(be->f1, val, sizeof(be->f1)); be->foc1 = true; be->foc2 = false;
            } else if (eid == 102 || eid == 212 || eid == 412) {
                rosie_strlcpy(be->f2, val, sizeof(be->f2)); be->foc1 = false; be->foc2 = true;
            } else if (eid == 121 || eid == 231) {
                rosie_strlcpy(be->s2_f1, val, sizeof(be->s2_f1)); be->foc1 = true; be->foc2 = false;
            } else if (eid == 122 || eid == 232) {
                rosie_strlcpy(be->s2_f2, val, sizeof(be->s2_f2)); be->foc1 = false; be->foc2 = true;
            } else if (be->foc2) {
                if (strstr(be->url, "deploy.local") || strstr(be->url, "support.local")) rosie_strlcpy(be->s2_f2, val, sizeof(be->s2_f2));
                else rosie_strlcpy(be->f2, val, sizeof(be->f2));
            } else {
                if (strstr(be->url, "deploy.local") || strstr(be->url, "support.local")) rosie_strlcpy(be->s2_f1, val, sizeof(be->s2_f1));
                else rosie_strlcpy(be->f1, val, sizeof(be->f1));
            }
            if (strstr(req, "\"submit\":true")) {
                if (be->scenario == 1 && strstr(be->url, "incidents.local/new") && be->f1[0] && be->f2[0]) {
                    be->inc_filed = true; rosie_strlcpy(be->url, "https://incidents.local/filed", sizeof(be->url));
                } else if (be->scenario == 1 && strstr(be->url, "deploy.local/canary") && be->s2_f1[0] && be->s2_f2[0]) {
                    be->canary_launched = true; rosie_strlcpy(be->url, "https://deploy.local/live", sizeof(be->url));
                } else if (be->scenario == 2 && strstr(be->url, "store.local") && be->f1[0] && be->f2[0]) {
                    be->order_placed = true; rosie_strlcpy(be->url, "https://store.local/receipt", sizeof(be->url));
                } else if (be->scenario == 2 && strstr(be->url, "support.local/ticket") && be->s2_f1[0] && be->s2_f2[0]) {
                    be->ticket_filed = true; rosie_strlcpy(be->url, "https://support.local/created", sizeof(be->url));
                } else if (be->scenario == 3 && be->f1[0]) {
                    be->token_verified = true; rosie_strlcpy(be->url, "https://verify.local/ok", sizeof(be->url));
                } else if (be->scenario == 4 && strstr(be->url, "staging.local/deploy") && be->f1[0] && be->f2[0]) {
                    be->staging_deployed = true; rosie_strlcpy(be->url, "https://staging.local/live", sizeof(be->url));
                }
            }
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"value\":\"%s\"}", rid, val);
        } else if (strstr(req, "\"op\":\"navigate\"")) {
            char u[192] = "";
            extract_json_val(req, "\"url\":\"", u, sizeof(u));
            if (u[0]) {
                rosie_strlcpy(be->prev_url, be->url, sizeof(be->prev_url));
                rosie_strlcpy(be->url, u, sizeof(be->url));
                be->foc1 = be->foc2 = false;
            }
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"url\":\"%s\"}", rid, be->url);
        } else if (strstr(req, "\"op\":\"back\"")) {
            be->back_used = true;
            if (be->prev_url[0]) rosie_strlcpy(be->url, be->prev_url, sizeof(be->url));
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"url\":\"%s\"}", rid, be->url);
        } else if (strstr(req, "\"op\":\"read\"")) {
            if (be->scenario == 1 && be->canary_launched) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Canary %s %s Live\"}", rid, be->s2_f1, be->s2_f2);
            } else if (be->scenario == 1 && be->inc_filed) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Filed INC-402 for %s (%s)\"}", rid, be->f1, be->f2);
            } else if (be->scenario == 2 && be->ticket_filed) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Support Ticket SUP-881 for %s (%s)\"}", rid, be->s2_f1, be->s2_f2);
            } else if (be->scenario == 2 && be->order_placed) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Order ORD-6182 Confirmed (%s)\"}", rid, be->f2);
            } else if (be->scenario == 3 && be->token_verified) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"VERIFIED-%s\"}", rid, be->f1);
            } else if (be->scenario == 4 && strstr(be->url, "docs.local")) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Target Cluster: ENV-EU-WEST\"}", rid);
            } else if (be->scenario == 4 && be->staging_deployed) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Deployed %s to %s\"}", rid, be->f1, be->f2);
            } else if (be->scenario == 5 && be->m5_audited) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Audit OK: AUD-2026\"}", rid);
            } else {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"%s\"}", rid, be->url);
            }
        } else {
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true}", rid);
        }

        uint8_t frame[3072];
        size_t flen = rosie_ws_encode_frame(frame, sizeof(frame), ROSIE_WS_OP_TEXT, true,
                                            (const uint8_t *)resp, strlen(resp));
        if (flen == 0u || !ws_raw_send(fd, frame, flen)) break;
    }

    rosie_ws_reader_clear(&r);
    rosie_sock_close(fd);
    return NULL;
}

/* ---------- Real Gemma 4 E4B Marathon Host ---------- */

typedef struct {
    RosieConfig      cfg;
    RosieCuBridge   *bridge;
    MarathonBrowser *browser;
    char             active_app[64];
    char             workspace[16];
    char             term_text[512];
    int              llm_calls;
    double           total_llm_ms;
} MarathonHost;

static bool mh_list_windows(void *ctx, char *out, size_t cap) {
    MarathonHost *h = (MarathonHost *)ctx;
    snprintf(out, cap, "  - [firefox] %s (ws %s)\n  - [kitty] zsh build-log (ws %s)\n",
             h->browser ? h->browser->url : "browser", h->workspace, h->workspace);
    return true;
}
static bool mh_switch_ws(void *ctx, const char *spec) {
    MarathonHost *h = (MarathonHost *)ctx;
    if (!spec || !*spec) return false;
    rosie_strlcpy(h->workspace, spec, sizeof(h->workspace));
    return true;
}
static bool mh_focus_win(void *ctx, const char *q) {
    MarathonHost *h = (MarathonHost *)ctx;
    if (!q || !*q) return false;
    if (ci_has(q, "kitty") || ci_has(q, "term")) { rosie_strlcpy(h->active_app, "kitty", sizeof(h->active_app)); return true; }
    if (ci_has(q, "firefox") || ci_has(q, "browser")) { rosie_strlcpy(h->active_app, "firefox", sizeof(h->active_app)); return true; }
    return false;
}
static bool mh_open_url(void *ctx, const char *url) {
    MarathonHost *h = (MarathonHost *)ctx;
    rosie_strlcpy(h->active_app, "firefox", sizeof(h->active_app));
    return h->bridge && rosie_cu_bridge_navigate(h->bridge, url, 1500);
}
static bool mh_run_shell(void *ctx, const char *cmd, char *out, size_t cap, int *rc_out) {
    (void)ctx;
    if (!cmd || !*cmd || !out || cap == 0u) return false;
    out[0] = '\0';
    FILE *fp = popen(cmd, "r");
    if (!fp) { if (rc_out) *rc_out = -1; return false; }
    size_t n = fread(out, 1u, cap - 1u, fp);
    out[n] = '\0';
    int st = pclose(fp);
    if (rc_out) *rc_out = st;
    rosie_str_trim_inplace(out);
    return st == 0;
}
static bool mh_capture_scene(void *ctx, RosieSceneGraph *sc, uint32_t *chg) {
    MarathonHost *h = (MarathonHost *)ctx;
    rosie_scene_init(sc, strcmp(h->active_app, "kitty") == 0 ? 2u : 1u,
                     1280, 720, h->active_app, h->active_app, (uint64_t)rosie_time_monotonic_us());
    if (strcmp(h->active_app, "firefox") == 0 && h->bridge && rosie_cu_bridge_connected(h->bridge)) {
        (void)rosie_cu_bridge_observe(h->bridge, sc, 1500);
    }
    if (chg) *chg = 0u;
    return true;
}
static bool mh_read_terminal(void *ctx, char *out, size_t cap) {
    MarathonHost *h = (MarathonHost *)ctx;
    if (strcmp(h->active_app, "kitty") != 0 || !h->term_text[0]) return false;
    rosie_strlcpy(out, h->term_text, cap);
    return true;
}
static bool mh_br_avail(void *ctx) {
    MarathonHost *h = (MarathonHost *)ctx;
    return h && strcmp(h->active_app, "firefox") == 0 && h->bridge && rosie_cu_bridge_connected(h->bridge);
}
static bool mh_br_click(void *ctx, uint32_t eid, const char *lbl) {
    MarathonHost *h = (MarathonHost *)ctx;
    return h && h->bridge && rosie_cu_bridge_click(h->bridge, eid, lbl, 1200);
}
static bool mh_br_type(void *ctx, uint32_t eid, const char *txt, bool sub) {
    MarathonHost *h = (MarathonHost *)ctx;
    return h && h->bridge && rosie_cu_bridge_type(h->bridge, eid, txt, sub, 1200);
}
static bool mh_br_nav(void *ctx, const char *url) {
    MarathonHost *h = (MarathonHost *)ctx;
    rosie_strlcpy(h->active_app, "firefox", sizeof(h->active_app));
    return h && h->bridge && rosie_cu_bridge_navigate(h->bridge, url, 1200);
}
static bool mh_br_read(void *ctx, char *out, size_t cap) {
    MarathonHost *h = (MarathonHost *)ctx;
    return h && h->bridge && rosie_cu_bridge_read_text(h->bridge, out, cap, 1200);
}
static bool mh_br_back(void *ctx) {
    MarathonHost *h = (MarathonHost *)ctx;
    return h && h->bridge && rosie_cu_bridge_back(h->bridge, 1200);
}
static bool mh_br_wait(void *ctx, const char *needle, int timeout_ms) {
    MarathonHost *h = (MarathonHost *)ctx;
    return h && h->bridge && rosie_cu_bridge_wait_text(h->bridge, needle, timeout_ms);
}
static bool mh_decide_gemma4(void *ctx, const char *sys_p, const char *usr_p, char *out, size_t cap) {
    MarathonHost *h = (MarathonHost *)ctx;
    int64_t t0 = rosie_time_monotonic_us();
    int max_tok = (strstr(sys_p, "mission splitter") != NULL || strstr(sys_p, "task planner") != NULL) ? 380 : 180;
    char *resp = rosie_gemma_generate_text(&h->cfg, sys_p, usr_p, 0.0f, max_tok, NULL, NULL);
    h->total_llm_ms += (double)(rosie_time_monotonic_us() - t0) / 1000.0;
    h->llm_calls++;
    if (!resp) return false;
    if (getenv("ROSIE_MARATHON_VERBOSE")) {
        fprintf(stderr, "    [gemma4] %.180s\n", resp);
    }
    rosie_strlcpy(out, resp, cap);
    free(resp);
    return true;
}
static void mh_sleep_zero(void *ctx, uint32_t ms) { (void)ctx; (void)ms; }
static bool mh_noop_key(const char *k) { (void)k; return true; }

static RosieAgentHost make_host(const char *qpath) {
    static const RosieCuInputBackend kIn = { .name = "mh-noop", .key_combo = mh_noop_key };
    RosieAgentHost host;
    memset(&host, 0, sizeof(host));
    host.name             = "real-gemma4-marathon";
    host.list_windows     = mh_list_windows;
    host.switch_workspace = mh_switch_ws;
    host.focus_window     = mh_focus_win;
    host.open_url         = mh_open_url;
    host.run_shell        = mh_run_shell;
    host.capture_scene    = mh_capture_scene;
    host.read_terminal    = mh_read_terminal;
    host.input            = &kIn;
    host.decide_next      = mh_decide_gemma4;
    host.sleep_ms         = mh_sleep_zero;
    host.bridge_available = mh_br_avail;
    host.bridge_click     = mh_br_click;
    host.bridge_type      = mh_br_type;
    host.bridge_navigate  = mh_br_nav;
    host.bridge_read      = mh_br_read;
    host.bridge_back      = mh_br_back;
    host.bridge_wait_text = mh_br_wait;
    host.queue_path       = qpath;
    host.task_auto_split  = true;
    return host;
}

static bool wait_done_auto(RosieAgent *ag, RosieAgentSnapshot *sn_out, RosieTaskQueue *q_out) {
    for (int i = 0; i < 18000; i++) {
        RosieAgentState st = rosie_agent_get_state(ag);
        if (st == ROSIE_AGENT_DONE || st == ROSIE_AGENT_FAILED || st == ROSIE_AGENT_STOPPED) break;
        if (st == ROSIE_AGENT_ASKING)     rosie_agent_reply(ag, "Proceed autonomously.");
        if (st == ROSIE_AGENT_CONFIRMING) rosie_agent_approve(ag);
        rosie_sleep_ms(10);
    }
    rosie_agent_get_snapshot(ag, sn_out);
    if (q_out) rosie_agent_copy_queue(ag, q_out);
    return sn_out->state == ROSIE_AGENT_DONE;
}

int main(void) {
    printf("==============================================================================\n");
    printf("  Rosie REAL Gemma 4 E4B Hierarchical Multi-Phase Marathon Bench (ZERO Mock)\n");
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

    RosieCuBridge *br = rosie_cu_bridge_start(0u);
    if (!br) return 1;

    MarathonBrowser browser;
    memset(&browser, 0, sizeof(browser));
    browser.port = rosie_cu_bridge_port(br);
    pthread_t bth;
    pthread_create(&bth, NULL, marathon_browser_thread, &browser);
    for (int i = 0; i < 200 && !rosie_cu_bridge_connected(br); i++) rosie_sleep_ms(10);
    if (!rosie_cu_bridge_connected(br)) return 1;

    FILE *f1 = fopen("/tmp/rosie_m19_svc.txt", "wb");
    if (f1) { fputs("SERVICE=SVC-904 VERSION=v5.1.0\n", f1); fclose(f1); }
    FILE *f2 = fopen("/tmp/rosie_m19_coupon.txt", "wb");
    if (f2) { fputs("COUPON=VIP-4490\n", f2); fclose(f2); }
    FILE *f3 = fopen("/tmp/rosie_m19_tok.txt", "wb");
    if (f3) { fputs("TOKEN=TOK-7731\n", f3); fclose(f3); }
    FILE *f4 = fopen("/tmp/rosie_m19_sha.txt", "wb");
    if (f4) { fputs("COMMIT=SHA-9F2A\n", f4); fclose(f4); }

    const char *qpath = "/tmp/rosie_m19_marathon_queue.json";
    int passed = 0, total = 8;
    double grand_ms = 0.0;
    int grand_calls = 0;

    /* ---- M-1: Automatic LLM Mission Split + Drift Recovery + 3-App Incident -> Canary ---- */
    {
        remove(qpath);
        memset(&browser.f1, 0, sizeof(browser.f1)); memset(&browser.f2, 0, sizeof(browser.f2));
        memset(&browser.s2_f1, 0, sizeof(browser.s2_f1)); memset(&browser.s2_f2, 0, sizeof(browser.s2_f2));
        browser.scenario = 1; browser.foc1 = browser.foc2 = false;
        browser.hijacked_once = browser.back_used = browser.inc_filed = browser.canary_launched = false;
        rosie_strlcpy(browser.url, "about:blank", sizeof(browser.url));

        MarathonHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));
        rosie_strlcpy(h.term_text, "cargo test\nerror[E0772]: tls handshake mismatch in net_tls.c\n", sizeof(h.term_text));

        RosieAgentHost host = make_host(qpath);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start_managed(
            ag,
            "First run shell `cat /tmp/rosie_m19_svc.txt` to get the Service ID and version, then focus kitty and READ_SCREEN to get the error code, then open https://incidents.local/new, enter Service ID and Error Code and click File Incident, then open https://deploy.local/canary, enter Service and Version and click Launch Canary, finally report the Service ID and version.",
            48u, true, false
        );
        RosieAgentSnapshot sn; RosieTaskQueue fq;
        bool done = wait_done_auto(ag, &sn, &fq);
        bool ok = done && fq.n_tasks >= 2u && browser.inc_filed && browser.canary_launched &&
                  ci_has(browser.f1, "SVC-904") && ci_has(browser.f2, "E0772") &&
                  ci_has(browser.s2_f1, "SVC-904") && ci_has(browser.s2_f2, "v5.1.0");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] M-1 Auto-Split 3-App Incident->Canary   phases=%u/%u steps=%2u facts=%2u llm=%2d (%.2fs)\n",
               ok ? "PASS" : "FAIL", fq.phases_completed, fq.n_tasks, sn.step, fq.n_facts,
               h.llm_calls, h.total_llm_ms / 1000.0);
        rosie_agent_free(ag);
    }

    /* ---- M-2: 4-Phase Cross-App Commerce & Support Chain ---- */
    {
        remove(qpath);
        memset(&browser.f1, 0, sizeof(browser.f1)); memset(&browser.f2, 0, sizeof(browser.f2));
        memset(&browser.s2_f1, 0, sizeof(browser.s2_f1)); memset(&browser.s2_f2, 0, sizeof(browser.s2_f2));
        browser.scenario = 2; browser.foc1 = browser.foc2 = false;
        browser.cookie_ok = browser.order_placed = browser.ticket_filed = false;
        rosie_strlcpy(browser.url, "https://store.local/home", sizeof(browser.url));

        MarathonHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));

        RosieAgentHost host = make_host(qpath);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start_managed(
            ag,
            "Read Coupon :: Run shell `cat /tmp/rosie_m19_coupon.txt` and finish with the coupon code || "
            "Checkout :: Open https://store.local/home, click Accept Cookies, fill Email with \"ada@rosie.local\" and Coupon Code with the carried coupon, click Complete Order, read the Order ID and finish with it || "
            "Support Ticket :: Open https://support.local/ticket, enter the carried Order ID into Order ID and the carried coupon into Coupon, click Submit Ticket, read the ticket ID and finish with both the Order ID and Support Ticket ID",
            48u, true, false
        );
        RosieAgentSnapshot sn; RosieTaskQueue fq;
        bool done = wait_done_auto(ag, &sn, &fq);
        bool ok = done && fq.n_tasks == 3u && browser.order_placed && browser.ticket_filed &&
                  ci_has(browser.f2, "VIP-4490") && ci_has(browser.s2_f1, "ORD-6182") &&
                  ci_has(browser.s2_f2, "VIP-4490") && ci_has(sn.status_line, "SUP-881");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] M-2 3-Phase Store->Support Carryover    phases=%u/%u steps=%2u facts=%2u llm=%2d (%.2fs) ans=\"%.32s\"\n",
               ok ? "PASS" : "FAIL", fq.phases_completed, fq.n_tasks, sn.step, fq.n_facts,
               h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
        rosie_agent_free(ag);
    }

    /* ---- M-3: Live Checkpoint -> Simulated Crash/Restart -> Disk Resume -> Skip P2 -> Carry Facts ---- */
    {
        remove(qpath);
        memset(&browser.f1, 0, sizeof(browser.f1));
        browser.scenario = 3; browser.foc1 = browser.token_verified = false;
        rosie_strlcpy(browser.url, "https://verify.local/check", sizeof(browser.url));

        MarathonHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));

        RosieAgentHost host = make_host(qpath);
        RosieAgent *ag1 = rosie_agent_new(&host, &h);
        rosie_agent_start_managed(
            ag1,
            "Read Token :: Run shell `cat /tmp/rosie_m19_tok.txt` and report the token || "
            "Optional Note :: Run shell `echo optional` and finish || "
            "Verify Token :: Open https://verify.local/check, enter the carried token into Access Token, click Verify Token, read the page and report the verification status",
            36u, true, true /* checkpoint_mode = true! */
        );
        /* Wait for Phase 1 checkpoint pause */
        for (int i = 0; i < 6000 && rosie_agent_get_state(ag1) != ROSIE_AGENT_CONFIRMING &&
                        rosie_agent_get_state(ag1) != ROSIE_AGENT_DONE &&
                        rosie_agent_get_state(ag1) != ROSIE_AGENT_FAILED; i++) {
            rosie_sleep_ms(10);
        }
        bool hit_ckpt = (rosie_agent_get_state(ag1) == ROSIE_AGENT_CONFIRMING);
        /* Simulate full daemon restart! */
        rosie_agent_stop(ag1);
        rosie_agent_free(ag1);

        RosieAgent *ag2 = rosie_agent_new(&host, &h);
        bool resumed = hit_ckpt && rosie_agent_resume_queue(ag2);
        bool skipped_p2 = false;
        if (resumed) {
            /* Skip Phase 2 immediately once Phase 2 starts! */
            rosie_sleep_ms(20);
            skipped_p2 = rosie_agent_skip_phase(ag2);
        }
        RosieAgentSnapshot sn; RosieTaskQueue fq;
        bool done = resumed && wait_done_auto(ag2, &sn, &fq);
        bool ok = hit_ckpt && resumed && skipped_p2 && done &&
                  browser.token_verified && ci_has(browser.f1, "TOK-7731") &&
                  fq.phases_skipped == 1u && fq.phases_completed == 2u;
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] M-3 Crash-Resume + Checkpoint + Skip P2 phases=%u/%u skip=%u tok=%-8s llm=%2d (%.2fs)\n",
               ok ? "PASS" : "FAIL", fq.phases_completed, fq.n_tasks, fq.phases_skipped, browser.f1,
               h.llm_calls, h.total_llm_ms / 1000.0);
        rosie_agent_free(ag2);
    }

    /* ---- M-4: 5-Phase Cross-App DevOps Marathon ---- */
    {
        remove(qpath);
        memset(&browser.f1, 0, sizeof(browser.f1)); memset(&browser.f2, 0, sizeof(browser.f2));
        browser.scenario = 4; browser.foc1 = browser.foc2 = browser.staging_deployed = false;
        rosie_strlcpy(browser.url, "about:blank", sizeof(browser.url));

        MarathonHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));
        rosie_strlcpy(h.term_text, "make test\nResult: PASS-42 tests ok\n", sizeof(h.term_text));

        RosieAgentHost host = make_host(qpath);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start_managed(
            ag,
            "Workspace :: Switch to workspace 4 and finish || "
            "Read SHA :: Run shell `cat /tmp/rosie_m19_sha.txt` and report the commit SHA || "
            "Check Tests :: Focus kitty and READ_SCREEN to verify the test result || "
            "Read Docs :: Open https://docs.local/env and READ_SCREEN to get the Target Cluster env || "
            "Deploy Staging :: Open https://staging.local/deploy, enter the carried commit SHA into Commit SHA and the carried cluster env into Cluster Env, click Deploy Staging, and finish",
            60u, true, false
        );
        RosieAgentSnapshot sn; RosieTaskQueue fq;
        bool done = wait_done_auto(ag, &sn, &fq);
        bool ok = done && fq.n_tasks == 5u && strcmp(h.workspace, "4") == 0 &&
                  browser.staging_deployed && ci_has(browser.f1, "SHA-9F2A") &&
                  ci_has(browser.f2, "ENV-EU-WEST");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] M-4 5-Phase Cross-App DevOps Marathon   phases=%u/%u steps=%2u facts=%2u llm=%2d (%.2fs)\n",
               ok ? "PASS" : "FAIL", fq.phases_completed, fq.n_tasks, sn.step, fq.n_facts,
               h.llm_calls, h.total_llm_ms / 1000.0);
        rosie_agent_free(ag);
    }

    /* ---- M-5: Transient Failure Auto-Retry + Dynamic Mid-Flight Sub-Task Append ---- */
    {
        remove(qpath);
        browser.scenario = 5; browser.m5_clicks = 0;
        browser.m5_reloaded = browser.m5_audited = false;
        rosie_strlcpy(browser.url, "https://ops.local/panel", sizeof(browser.url));

        MarathonHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));

        RosieAgentHost host = make_host(qpath);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start_managed(
            ag,
            "Open https://ops.local/panel and click Reload Cache to reload the cache",
            10u, false, false
        );
        /* Dynamically append a 2nd manageable phase mid-flight while Phase 1 is running! */
        rosie_sleep_ms(30);
        bool added = rosie_agent_add_subtask(
            ag, "Run Audit",
            "Open https://ops.local/panel, click Run Audit, read the audit code, and finish with it"
        );
        RosieAgentSnapshot sn; RosieTaskQueue fq;
        bool done = wait_done_auto(ag, &sn, &fq);
        bool ok = added && done && browser.m5_reloaded && browser.m5_audited &&
                  fq.n_tasks == 2u && ci_has(sn.status_line, "AUD-2026");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] M-5 Retry + Dynamic Mid-Flight Append   phases=%u/%u retries=%u steps=%2u llm=%2d (%.2fs) ans=\"%.24s\"\n",
               ok ? "PASS" : "FAIL", fq.phases_completed, fq.n_tasks, fq.phases_retried, sn.step,
               h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
        rosie_agent_free(ag);
    }

    /* ---- M-6: Fluent Natural-Language Mid-Flight Auto-Add (Zero Keywords!) ---- */
    {
        remove(qpath);
        browser.scenario = 5; browser.m5_clicks = 0;
        browser.m5_reloaded = browser.m5_audited = false;
        rosie_strlcpy(browser.url, "https://ops.local/panel", sizeof(browser.url));

        MarathonHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));

        RosieAgentHost host = make_host(qpath);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start_managed(
            ag,
            "Open https://ops.local/panel and click Reload Cache to reload the cache",
            12u, false, false
        );
        /* Speak naturally mid-flight while Phase 1 is running — NO explicit add command! */
        rosie_sleep_ms(35);
        bool steered = rosie_agent_steer(
            ag,
            "oh by the way, after you finish that also open https://ops.local/panel, click Run Audit, read the audit code, and report it"
        );
        RosieAgentSnapshot sn; RosieTaskQueue fq;
        bool done = wait_done_auto(ag, &sn, &fq);
        bool ok = steered && done && browser.m5_reloaded && browser.m5_audited &&
                  fq.n_tasks >= 2u && ci_has(sn.status_line, "AUD-2026");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] M-6 Fluent NL Mid-Flight Auto-Add       phases=%u/%u steps=%2u llm=%2d (%.2fs) ans=\"%.24s\"\n",
               ok ? "PASS" : "FAIL", fq.phases_completed, fq.n_tasks, sn.step,
               h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
        rosie_agent_free(ag);
    }

    /* ---- M-7: Fluent Natural-Language Mid-Flight Auto-Replan with Carried Facts ---- */
    {
        remove(qpath);
        memset(&browser.f1, 0, sizeof(browser.f1));
        browser.scenario = 3; browser.foc1 = browser.token_verified = false;
        rosie_strlcpy(browser.url, "about:blank", sizeof(browser.url));

        MarathonHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));

        RosieAgentHost host = make_host(qpath);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start_managed(
            ag,
            "Read Token :: Run shell `cat /tmp/rosie_m19_tok.txt` and report the token || "
            "Staging Echo :: Run shell `echo staging` and finish",
            32u, true, true /* checkpoint_mode = true */
        );
        /* Wait for Phase 1 checkpoint pause (TOK-7731 is now carried!) */
        for (int i = 0; i < 6000 && rosie_agent_get_state(ag) != ROSIE_AGENT_CONFIRMING &&
                        rosie_agent_get_state(ag) != ROSIE_AGENT_DONE &&
                        rosie_agent_get_state(ag) != ROSIE_AGENT_FAILED; i++) {
            rosie_sleep_ms(10);
        }
        bool hit_ckpt = (rosie_agent_get_state(ag) == ROSIE_AGENT_CONFIRMING);
        /* Naturally redirect the remaining plan to a brand-new target using carried TOK-7731! */
        bool steered = hit_ckpt && rosie_agent_steer(
            ag,
            "actually forget staging, change the plan to open https://verify.local/check, enter the carried token into Access Token, click Verify Token, and report the verification status"
        );
        RosieAgentSnapshot sn; RosieTaskQueue fq;
        bool done = steered && wait_done_auto(ag, &sn, &fq);
        bool ok = hit_ckpt && steered && done &&
                  browser.token_verified && ci_has(browser.f1, "TOK-7731");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] M-7 Fluent NL Auto-Replan + Carryover   phases=%u/%u tok=%-8s llm=%2d (%.2fs)\n",
               ok ? "PASS" : "FAIL", fq.phases_completed, fq.n_tasks, browser.f1,
               h.llm_calls, h.total_llm_ms / 1000.0);
        rosie_agent_free(ag);
    }

    /* ---- M-8: Fluent Natural-Language Mid-Flight Auto-Skip (Zero Keywords!) ---- */
    {
        remove(qpath);
        memset(&browser.f1, 0, sizeof(browser.f1));
        browser.scenario = 3; browser.foc1 = browser.token_verified = false;
        rosie_strlcpy(browser.url, "about:blank", sizeof(browser.url));

        MarathonHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));

        RosieAgentHost host = make_host(qpath);
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start_managed(
            ag,
            "Read Token :: Run shell `cat /tmp/rosie_m19_tok.txt` and report the token || "
            "Optional Note :: Run shell `echo optional` and finish || "
            "Verify Token :: Open https://verify.local/check, enter the carried token into Access Token, click Verify Token, and report the verification status",
            36u, true, true /* checkpoint_mode = true */
        );
        /* Wait for Phase 1 checkpoint (active_idx is now Phase 2 = Optional Note!) */
        for (int i = 0; i < 6000 && rosie_agent_get_state(ag) != ROSIE_AGENT_CONFIRMING &&
                        rosie_agent_get_state(ag) != ROSIE_AGENT_DONE &&
                        rosie_agent_get_state(ag) != ROSIE_AGENT_FAILED; i++) {
            rosie_sleep_ms(10);
        }
        bool hit_ckpt = (rosie_agent_get_state(ag) == ROSIE_AGENT_CONFIRMING);
        /* Naturally tell Rosie to skip the optional phase! */
        bool steered = hit_ckpt && rosie_agent_steer(
            ag,
            "forget that optional note part and just jump straight to the next phase"
        );
        RosieAgentSnapshot sn; RosieTaskQueue fq;
        bool done = steered && wait_done_auto(ag, &sn, &fq);
        bool ok = hit_ckpt && steered && done &&
                  fq.phases_skipped == 1u && fq.phases_completed == 2u &&
                  browser.token_verified && ci_has(browser.f1, "TOK-7731");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] M-8 Fluent NL Mid-Flight Auto-Skip      phases=%u/%u skip=%u tok=%-8s llm=%2d (%.2fs)\n",
               ok ? "PASS" : "FAIL", fq.phases_completed, fq.n_tasks, fq.phases_skipped, browser.f1,
               h.llm_calls, h.total_llm_ms / 1000.0);
        rosie_agent_free(ag);
    }

    remove(qpath);
    remove("/tmp/rosie_m19_svc.txt");
    remove("/tmp/rosie_m19_coupon.txt");
    remove("/tmp/rosie_m19_tok.txt");
    remove("/tmp/rosie_m19_sha.txt");
    browser.stop = true;
    pthread_join(bth, NULL);
    rosie_cu_bridge_stop(br);
    rosie_config_clear(&cfg);

    printf("------------------------------------------------------------------------------\n");
    printf("  REAL GEMMA 4 E4B MARATHON RESULT: %d/%d (%.1f%%) | %d LLM calls | %.2fs (%.0f ms/call)\n",
           passed, total, 100.0 * (double)passed / (double)total,
           grand_calls, grand_ms / 1000.0,
           grand_calls > 0 ? (grand_ms / (double)grand_calls) : 0.0);
    printf("==============================================================================\n");
    return (passed >= 7) ? 0 : 1;
}
