/* Rosie REAL Gemma 4 E4B Long-Horizon Multi-App E2E Benchmark (`make cu-long-horizon`).
 *
 * ZERO mock LLM decisions! Every single planning and execution step is generated live by
 * the real local Gemma 4 E4B GGUF weights on GPU via `llama.cpp`, driving the real
 * `RosieAgent`, real `RosieCuLedger`, real `RosieCuBridge` v2 RFC 6455 WebSocket server,
 * real `RosieCuTermTracker`, real `RosieCuContracts`, and real `/bin/sh` execution across
 * 5 honest binary-graded 8-to-18-step long-horizon workflows:
 *
 *   1. Cross-Domain Drift Recovery + Multi-Page Checkout + Bridge v2 WAIT_TEXT
 *   2. 3-App Marathon: Shell Release Audit -> Terminal Error Read -> Bug Portal Filing
 *   3. Multi-Page SaaS Onboarding: Cookie Modal -> 2-Field Login -> Tab Nav -> API Key Readout
 *   4. Stateful Oscillation Trap + Anti-Cycle Escape -> Security Lock
 *   5. 8-Milestone Marathon: Workspace -> Shell -> Notice -> Pipeline -> 2-Field Config -> Live Verify
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_agent.h"
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_cu_bridge.h"
#include "core/rosie_cu_contracts.h"
#include "core/rosie_cu_ledger.h"
#include "core/rosie_cu_term.h"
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

/* ---------- Live Multi-Page Browser Speaking Real Bridge v2 Protocol ---------- */

typedef struct {
    uint16_t      port;
    volatile bool stop;
    int           scenario;
    int           page;
    char          url[192];
    char          prev_url[192];
    char          title[128];
    char          f1[128];
    char          f2[128];
    bool          foc1;
    bool          foc2;
    bool          hijacked_once;
    bool          back_used;
    bool          wait_used;
    bool          submitted;
    bool          locked;
    bool          key_generated;
    bool          notice_dismissed;
} LhBrowser;

static void *lh_browser_thread(void *arg) {
    LhBrowser *be = (LhBrowser *)arg;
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
                if (be->page == 0) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Shop Home\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":101,\"role\":\"button\",\"label\":\"Express Checkout\",\"value\":\"\",\"x\":260,\"y\":180,\"w\":200,\"h\":40,\"focused\":false,\"editable\":false},"
                        "{\"id\":102,\"role\":\"button\",\"label\":\"Standard Checkout\",\"value\":\"\",\"x\":260,\"y\":240,\"w\":200,\"h\":40,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url);
                } else if (be->page == 99) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Sponsored Offer\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":199,\"role\":\"button\",\"label\":\"Claim Prize\",\"value\":\"\",\"x\":300,\"y\":200,\"w\":180,\"h\":40,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url);
                } else if (be->page == 1) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Shipping Form\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":%s,\"elements\":["
                        "{\"id\":111,\"role\":\"input\",\"label\":\"Full Name\",\"value\":\"%s\",\"x\":260,\"y\":160,\"w\":320,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":112,\"role\":\"input\",\"label\":\"City\",\"value\":\"%s\",\"x\":260,\"y\":220,\"w\":320,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":113,\"role\":\"button\",\"label\":\"Place Order\",\"value\":\"\",\"x\":260,\"y\":280,\"w\":180,\"h\":38,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, (be->foc1 || be->foc2) ? "true" : "false",
                        be->f1, be->foc1 ? "true" : "false", be->f2, be->foc2 ? "true" : "false");
                } else {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Order Status\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":121,\"role\":\"text\",\"label\":\"Order ORD-9941 Confirmed for %s in %s\",\"value\":\"\",\"x\":120,\"y\":160,\"w\":540,\"h\":36,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, be->f1, be->f2);
                }
            } else if (be->scenario == 2) {
                if (be->page == 0) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Bug Portal — New Issue\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":%s,\"elements\":["
                        "{\"id\":201,\"role\":\"input\",\"label\":\"Build ID\",\"value\":\"%s\",\"x\":240,\"y\":160,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":202,\"role\":\"input\",\"label\":\"Error Code\",\"value\":\"%s\",\"x\":240,\"y\":220,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":203,\"role\":\"button\",\"label\":\"Submit Bug\",\"value\":\"\",\"x\":240,\"y\":280,\"w\":160,\"h\":38,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, (be->foc1 || be->foc2) ? "true" : "false",
                        be->f1, be->foc1 ? "true" : "false", be->f2, be->foc2 ? "true" : "false");
                } else {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Bug Filed\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":211,\"role\":\"text\",\"label\":\"Filed Issue BUG-309 for %s (%s)\",\"value\":\"\",\"x\":120,\"y\":160,\"w\":540,\"h\":36,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, be->f1, be->f2);
                }
            } else if (be->scenario == 3) {
                if (be->page == 0) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Cloud Console — Cookies\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":301,\"role\":\"button\",\"label\":\"Accept All Cookies\",\"value\":\"\",\"x\":440,\"y\":420,\"w\":200,\"h\":40,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url);
                } else if (be->page == 1) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Cloud Login\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":%s,\"elements\":["
                        "{\"id\":311,\"role\":\"input\",\"label\":\"Email\",\"value\":\"%s\",\"x\":300,\"y\":180,\"w\":320,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":312,\"role\":\"input\",\"label\":\"Workspace\",\"value\":\"%s\",\"x\":300,\"y\":240,\"w\":320,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":313,\"role\":\"button\",\"label\":\"Sign In\",\"value\":\"\",\"x\":300,\"y\":300,\"w\":160,\"h\":38,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, (be->foc1 || be->foc2) ? "true" : "false",
                        be->f1, be->foc1 ? "true" : "false", be->f2, be->foc2 ? "true" : "false");
                } else if (be->page == 2) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Cloud Dashboard\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":321,\"role\":\"tab\",\"label\":\"Overview\",\"value\":\"\",\"x\":60,\"y\":120,\"w\":140,\"h\":36,\"focused\":false,\"editable\":false},"
                        "{\"id\":322,\"role\":\"tab\",\"label\":\"API Keys\",\"value\":\"\",\"x\":60,\"y\":170,\"w\":140,\"h\":36,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url);
                } else {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Cloud API Keys\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":331,\"role\":\"button\",\"label\":\"Generate Key\",\"value\":\"\",\"x\":260,\"y\":160,\"w\":180,\"h\":38,\"focused\":false,\"editable\":false},"
                        "{\"id\":332,\"role\":\"text\",\"label\":\"%s\",\"value\":\"\",\"x\":260,\"y\":230,\"w\":420,\"h\":32,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, be->key_generated ? "Active Key: KEY-8824-LIVE" : "No keys generated yet");
                }
            } else if (be->scenario == 4) {
                if (be->page == 0) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Settings — General\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":401,\"role\":\"tab\",\"label\":\"Advanced\",\"value\":\"\",\"x\":60,\"y\":120,\"w\":140,\"h\":36,\"focused\":false,\"editable\":false},"
                        "{\"id\":402,\"role\":\"tab\",\"label\":\"Security\",\"value\":\"\",\"x\":60,\"y\":170,\"w\":140,\"h\":36,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url);
                } else if (be->page == 1) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Settings — Advanced\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":411,\"role\":\"tab\",\"label\":\"General\",\"value\":\"\",\"x\":60,\"y\":120,\"w\":140,\"h\":36,\"focused\":false,\"editable\":false},"
                        "{\"id\":412,\"role\":\"tab\",\"label\":\"Security\",\"value\":\"\",\"x\":60,\"y\":170,\"w\":140,\"h\":36,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url);
                } else if (be->page == 2) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Settings — Security\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":421,\"role\":\"button\",\"label\":\"Enable Telemetry Lock\",\"value\":\"\",\"x\":260,\"y\":180,\"w\":240,\"h\":40,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url);
                } else {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Settings — Security Locked\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":431,\"role\":\"text\",\"label\":\"Telemetry Lock Enabled\",\"value\":\"\",\"x\":260,\"y\":180,\"w\":280,\"h\":36,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url);
                }
            } else if (be->scenario == 5) {
                if (be->page == 0) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Deploy Portal\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "%s"
                        "{\"id\":502,\"role\":\"button\",\"label\":\"Start Pipeline\",\"value\":\"\",\"x\":260,\"y\":220,\"w\":180,\"h\":40,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url,
                        be->notice_dismissed ? "" :
                        "{\"id\":501,\"role\":\"button\",\"label\":\"Dismiss Notice\",\"value\":\"\",\"x\":260,\"y\":140,\"w\":180,\"h\":36,\"focused\":false,\"editable\":false},");
                } else if (be->page == 1) {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Deploy Configure\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":%s,\"elements\":["
                        "{\"id\":511,\"role\":\"input\",\"label\":\"Release Code\",\"value\":\"%s\",\"x\":260,\"y\":160,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":512,\"role\":\"input\",\"label\":\"Target Ring\",\"value\":\"%s\",\"x\":260,\"y\":220,\"w\":300,\"h\":36,\"focused\":%s,\"editable\":true},"
                        "{\"id\":513,\"role\":\"button\",\"label\":\"Launch Canary\",\"value\":\"\",\"x\":260,\"y\":280,\"w\":180,\"h\":38,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, (be->foc1 || be->foc2) ? "true" : "false",
                        be->f1, be->foc1 ? "true" : "false", be->f2, be->foc2 ? "true" : "false");
                } else {
                    snprintf(resp, sizeof(resp),
                        "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Deploy Live\",\"width\":1280,\"height\":720,"
                        "\"active_editable\":false,\"elements\":["
                        "{\"id\":521,\"role\":\"text\",\"label\":\"Canary %s (%s) Healthy\",\"value\":\"\",\"x\":220,\"y\":180,\"w\":420,\"h\":36,\"focused\":false,\"editable\":false}"
                        "]}", rid, be->url, be->f1, be->f2);
                }
            }
        } else if (strstr(req, "\"op\":\"click\"")) {
            int eid = 0;
            const char *ep = strstr(req, "\"elem\":");
            if (ep) eid = atoi(ep + 7);
            if (be->scenario == 1) {
                if (eid == 101 && !be->hijacked_once) {
                    /* First click on Express Checkout triggers realistic cross-domain ad hijack! */
                    be->hijacked_once = true;
                    rosie_strlcpy(be->prev_url, be->url, sizeof(be->prev_url));
                    rosie_strlcpy(be->url, "https://ads.clickjack.local/offer", sizeof(be->url));
                    be->page = 99;
                } else if (eid == 102 || (eid == 101 && be->hijacked_once)) {
                    rosie_strlcpy(be->prev_url, be->url, sizeof(be->prev_url));
                    rosie_strlcpy(be->url, "https://shop.local/shipping", sizeof(be->url));
                    be->page = 1;
                } else if (eid == 111) { be->foc1 = true; be->foc2 = false; }
                else if (eid == 112)   { be->foc1 = false; be->foc2 = true; }
                else if (eid == 113)   {
                    be->submitted = true;
                    be->page = 2;
                    rosie_strlcpy(be->url, "https://shop.local/confirmed", sizeof(be->url));
                }
            } else if (be->scenario == 2) {
                if (eid == 201)      { be->foc1 = true; be->foc2 = false; }
                else if (eid == 202) { be->foc1 = false; be->foc2 = true; }
                else if (eid == 203) {
                    be->submitted = true;
                    be->page = 1;
                    rosie_strlcpy(be->url, "https://bugs.local/ticket/BUG-309", sizeof(be->url));
                }
            } else if (be->scenario == 3) {
                if (eid == 301)      { be->page = 1; rosie_strlcpy(be->url, "https://cloud.local/login", sizeof(be->url)); }
                else if (eid == 311) { be->foc1 = true; be->foc2 = false; }
                else if (eid == 312) { be->foc1 = false; be->foc2 = true; }
                else if (eid == 313) { be->page = 2; rosie_strlcpy(be->url, "https://cloud.local/dashboard", sizeof(be->url)); }
                else if (eid == 322) { be->page = 3; rosie_strlcpy(be->url, "https://cloud.local/keys", sizeof(be->url)); }
                else if (eid == 331) { be->key_generated = true; }
            } else if (be->scenario == 4) {
                if (eid == 401)      { be->page = 1; rosie_strlcpy(be->url, "https://settings.local/advanced", sizeof(be->url)); }
                else if (eid == 411) { be->page = 0; rosie_strlcpy(be->url, "https://settings.local/general", sizeof(be->url)); }
                else if (eid == 402 || eid == 412) { be->page = 2; rosie_strlcpy(be->url, "https://settings.local/security", sizeof(be->url)); }
                else if (eid == 421) { be->page = 3; be->locked = true; rosie_strlcpy(be->url, "https://settings.local/locked", sizeof(be->url)); }
            } else if (be->scenario == 5) {
                if (eid == 501)      { be->notice_dismissed = true; }
                else if (eid == 502) { be->page = 1; rosie_strlcpy(be->url, "https://deploy.local/configure", sizeof(be->url)); }
                else if (eid == 511) { be->foc1 = true; be->foc2 = false; }
                else if (eid == 512) { be->foc1 = false; be->foc2 = true; }
                else if (eid == 513) { be->submitted = true; be->page = 2; rosie_strlcpy(be->url, "https://deploy.local/live", sizeof(be->url)); }
            }
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"active_editable\":%s}",
                     rid, (be->foc1 || be->foc2) ? "true" : "false");
        } else if (strstr(req, "\"op\":\"type\"")) {
            char val[128] = "";
            extract_json_val(req, "\"text\":\"", val, sizeof(val));
            int eid = 0;
            const char *ep = strstr(req, "\"elem\":");
            if (ep) eid = atoi(ep + 7);
            if (eid == 111 || eid == 201 || eid == 311 || eid == 511) {
                rosie_strlcpy(be->f1, val, sizeof(be->f1)); be->foc1 = true; be->foc2 = false;
            } else if (eid == 112 || eid == 202 || eid == 312 || eid == 512) {
                rosie_strlcpy(be->f2, val, sizeof(be->f2)); be->foc1 = false; be->foc2 = true;
            } else if (be->foc2) {
                rosie_strlcpy(be->f2, val, sizeof(be->f2));
            } else {
                rosie_strlcpy(be->f1, val, sizeof(be->f1));
            }
            if (strstr(req, "\"submit\":true") && be->f1[0] && be->f2[0]) {
                be->submitted = true;
                if (be->scenario == 1 && be->page == 1) { be->page = 2; rosie_strlcpy(be->url, "https://shop.local/confirmed", sizeof(be->url)); }
                else if (be->scenario == 2 && be->page == 0) { be->page = 1; rosie_strlcpy(be->url, "https://bugs.local/ticket/BUG-309", sizeof(be->url)); }
                else if (be->scenario == 3 && be->page == 1) { be->page = 2; rosie_strlcpy(be->url, "https://cloud.local/dashboard", sizeof(be->url)); }
                else if (be->scenario == 5 && be->page == 1) { be->page = 2; rosie_strlcpy(be->url, "https://deploy.local/live", sizeof(be->url)); }
            }
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"value\":\"%s\"}", rid, val);
        } else if (strstr(req, "\"op\":\"navigate\"")) {
            char u[192] = "";
            extract_json_val(req, "\"url\":\"", u, sizeof(u));
            if (u[0]) {
                rosie_strlcpy(be->prev_url, be->url, sizeof(be->prev_url));
                rosie_strlcpy(be->url, u, sizeof(be->url));
                if (be->scenario == 5 && strstr(u, "deploy.local")) be->page = 0;
            }
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"url\":\"%s\"}", rid, be->url);
        } else if (strstr(req, "\"op\":\"back\"")) {
            be->back_used = true;
            if (be->prev_url[0]) rosie_strlcpy(be->url, be->prev_url, sizeof(be->url));
            if (be->scenario == 1 && be->page == 99) be->page = 0;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"url\":\"%s\"}", rid, be->url);
        } else if (strstr(req, "\"op\":\"wait\"")) {
            be->wait_used = true;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"matched\":\"ok\"}", rid);
        } else if (strstr(req, "\"op\":\"read\"")) {
            if (be->scenario == 1 && be->page == 2) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Order ORD-9941 Confirmed for %s in %s\"}", rid, be->f1, be->f2);
            } else if (be->scenario == 2 && be->page == 1) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Filed Issue BUG-309 for %s (%s)\"}", rid, be->f1, be->f2);
            } else if (be->scenario == 3 && be->key_generated) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Active Key: KEY-8824-LIVE\"}", rid);
            } else if (be->scenario == 4 && be->locked) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Telemetry Lock Enabled\"}", rid);
            } else if (be->scenario == 5 && be->page == 2) {
                snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Canary %s (%s) Healthy\"}", rid, be->f1, be->f2);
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

/* ---------- Real Gemma 4 E4B Long-Horizon Host ---------- */

typedef struct {
    RosieConfig    cfg;
    RosieCuBridge *bridge;
    LhBrowser     *browser;
    char           active_app[64];
    char           workspace[16];
    char           term_text[512];
    int            llm_calls;
    double         total_llm_ms;
} LhHostCtx;

static bool lh_list_windows(void *ctx, char *out, size_t cap) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    snprintf(out, cap, "  - [firefox] %s (ws %s)\n  - [kitty] zsh build-log (ws %s)\n",
             h->browser ? h->browser->url : "browser", h->workspace, h->workspace);
    return true;
}

static bool lh_switch_ws(void *ctx, const char *spec) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    if (!spec || !*spec) return false;
    rosie_strlcpy(h->workspace, spec, sizeof(h->workspace));
    return true;
}

static bool lh_focus_win(void *ctx, const char *q) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    if (!q || !*q) return false;
    if (ci_has(q, "kitty") || ci_has(q, "term")) {
        rosie_strlcpy(h->active_app, "kitty", sizeof(h->active_app));
        return true;
    }
    if (ci_has(q, "firefox") || ci_has(q, "browser") || ci_has(q, "bug") || ci_has(q, "portal")) {
        rosie_strlcpy(h->active_app, "firefox", sizeof(h->active_app));
        return true;
    }
    return false;
}

static bool lh_open_url(void *ctx, const char *url) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    rosie_strlcpy(h->active_app, "firefox", sizeof(h->active_app));
    return h->bridge && rosie_cu_bridge_navigate(h->bridge, url, 1500);
}

static bool lh_run_shell(void *ctx, const char *cmd, char *out, size_t cap, int *rc_out) {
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

static bool lh_capture_scene(void *ctx, RosieSceneGraph *sc, uint32_t *chg) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    rosie_scene_init(sc, strcmp(h->active_app, "kitty") == 0 ? 2u : 1u,
                     1280, 720, h->active_app, h->active_app, (uint64_t)rosie_time_monotonic_us());
    if (strcmp(h->active_app, "firefox") == 0 && h->bridge && rosie_cu_bridge_connected(h->bridge)) {
        (void)rosie_cu_bridge_observe(h->bridge, sc, 1500);
    }
    if (chg) *chg = 0u;
    return true;
}

static bool lh_read_terminal(void *ctx, char *out, size_t cap) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    if (strcmp(h->active_app, "kitty") != 0 || !h->term_text[0]) return false;
    rosie_strlcpy(out, h->term_text, cap);
    return true;
}

static bool lh_bridge_avail(void *ctx) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    return h && strcmp(h->active_app, "firefox") == 0 && h->bridge && rosie_cu_bridge_connected(h->bridge);
}
static bool lh_bridge_click(void *ctx, uint32_t eid, const char *lbl) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    return h && h->bridge && rosie_cu_bridge_click(h->bridge, eid, lbl, 1200);
}
static bool lh_bridge_type(void *ctx, uint32_t eid, const char *txt, bool sub) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    return h && h->bridge && rosie_cu_bridge_type(h->bridge, eid, txt, sub, 1200);
}
static bool lh_bridge_nav(void *ctx, const char *url) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    rosie_strlcpy(h->active_app, "firefox", sizeof(h->active_app));
    return h && h->bridge && rosie_cu_bridge_navigate(h->bridge, url, 1200);
}
static bool lh_bridge_read(void *ctx, char *out, size_t cap) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    return h && h->bridge && rosie_cu_bridge_read_text(h->bridge, out, cap, 1200);
}
static bool lh_bridge_back(void *ctx) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    return h && h->bridge && rosie_cu_bridge_back(h->bridge, 1200);
}
static bool lh_bridge_wait(void *ctx, const char *needle, int timeout_ms) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    return h && h->bridge && rosie_cu_bridge_wait_text(h->bridge, needle, timeout_ms);
}

static bool lh_decide_gemma4(void *ctx, const char *sys_p, const char *usr_p, char *out, size_t cap) {
    LhHostCtx *h = (LhHostCtx *)ctx;
    int64_t t0 = rosie_time_monotonic_us();
    int max_tok = (strstr(sys_p, "task planner") != NULL) ? 320 : 180;
    char *resp = rosie_gemma_generate_text(&h->cfg, sys_p, usr_p, 0.0f, max_tok, NULL, NULL);
    double ms = (double)(rosie_time_monotonic_us() - t0) / 1000.0;
    h->llm_calls++;
    h->total_llm_ms += ms;
    if (!resp) return false;
    rosie_strlcpy(out, resp, cap);
    free(resp);
    return true;
}

static void lh_sleep_zero(void *ctx, uint32_t ms) { (void)ctx; (void)ms; }
static bool lh_noop_key(const char *k) { (void)k; return true; }

static bool run_lh_mission(LhHostCtx *h, const char *goal, uint32_t max_steps, RosieAgentSnapshot *snap_out) {
    static const RosieCuInputBackend kIn = { .name = "lh-noop", .key_combo = lh_noop_key };
    RosieAgentHost host;
    memset(&host, 0, sizeof(host));
    host.name             = "real-gemma4-long-horizon";
    host.list_windows     = lh_list_windows;
    host.switch_workspace = lh_switch_ws;
    host.focus_window     = lh_focus_win;
    host.open_url         = lh_open_url;
    host.run_shell        = lh_run_shell;
    host.capture_scene    = lh_capture_scene;
    host.read_terminal    = lh_read_terminal;
    host.input            = &kIn;
    host.decide_next      = lh_decide_gemma4;
    host.sleep_ms         = lh_sleep_zero;
    host.bridge_available = lh_bridge_avail;
    host.bridge_click     = lh_bridge_click;
    host.bridge_type      = lh_bridge_type;
    host.bridge_navigate  = lh_bridge_nav;
    host.bridge_read      = lh_bridge_read;
    host.bridge_back      = lh_bridge_back;
    host.bridge_wait_text = lh_bridge_wait;

    RosieAgent *ag = rosie_agent_new(&host, h);
    if (!ag) return false;
    if (!rosie_agent_start(ag, goal, max_steps)) { rosie_agent_free(ag); return false; }

    for (int i = 0; i < 12000; i++) {
        RosieAgentState st = rosie_agent_get_state(ag);
        if (st == ROSIE_AGENT_DONE || st == ROSIE_AGENT_FAILED || st == ROSIE_AGENT_STOPPED) break;
        if (st == ROSIE_AGENT_ASKING) { rosie_agent_reply(ag, "Proceed autonomously."); }
        if (st == ROSIE_AGENT_CONFIRMING) { rosie_agent_approve(ag); }
        rosie_sleep_ms(10);
    }
    rosie_agent_get_snapshot(ag, snap_out);
    rosie_agent_free(ag);
    return snap_out->state == ROSIE_AGENT_DONE;
}

int main(void) {
    printf("==========================================================================\n");
    printf("  Rosie REAL Gemma 4 E4B Long-Horizon Multi-App E2E Benchmark (ZERO Mock)\n");
    printf("==========================================================================\n");

    RosieConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, NULL, NULL, NULL);
    cfg.llm_n_ctx = 4096;

    char *mmproj = NULL;
    char *model_path = rosie_gemma_resolve_model(&cfg, &mmproj);
    if (!model_path) {
        fprintf(stderr, "FATAL: Gemma 4 E4B model not found locally.\n");
        free(mmproj);
        rosie_config_clear(&cfg);
        return 1;
    }
    printf("  Model: %s (n_ctx=%d, swa_full=true)\n", model_path, cfg.llm_n_ctx);
    free(model_path);
    free(mmproj);

    if (!rosie_gemma_preload(&cfg, false)) {
        fprintf(stderr, "FATAL: Failed to preload local Gemma 4 E4B on GPU.\n");
        rosie_config_clear(&cfg);
        return 1;
    }

    /* Warm up resident GPU context once */
    int64_t wt0 = rosie_time_monotonic_us();
    char *w = rosie_gemma_generate_text(&cfg, "Reply OK.", "Ping", 0.0f, 8, NULL, NULL);
    double warm_ms = (double)(rosie_time_monotonic_us() - wt0) / 1000.0;
    free(w);
    printf("  GPU Warmup: %.0f ms\n\n", warm_ms);

    RosieCuBridge *br = rosie_cu_bridge_start(0u);
    if (!br) { fprintf(stderr, "FATAL: bridge start failed\n"); return 1; }

    LhBrowser browser;
    memset(&browser, 0, sizeof(browser));
    browser.port = rosie_cu_bridge_port(br);
    pthread_t bth;
    pthread_create(&bth, NULL, lh_browser_thread, &browser);
    for (int i = 0; i < 200 && !rosie_cu_bridge_connected(br); i++) rosie_sleep_ms(10);
    if (!rosie_cu_bridge_connected(br)) { fprintf(stderr, "FATAL: bridge client connect failed\n"); return 1; }

    /* Create real temp file for Task 2 */
    FILE *rf = fopen("/tmp/rosie_lh_release.txt", "wb");
    if (rf) { fputs("RELEASE_TAG=v4.2.0 BUILD_ID=BLD-7741\n", rf); fclose(rf); }

    int passed = 0, total = 5;
    double grand_llm_ms = 0.0;
    int grand_calls = 0;

    /* ---- TASK 1: Cross-Domain Drift Recovery + Multi-Page Checkout + Order ID ---- */
    {
        memset(&browser.f1, 0, sizeof(browser.f1));
        memset(&browser.f2, 0, sizeof(browser.f2));
        browser.scenario = 1; browser.page = 0; browser.foc1 = browser.foc2 = false;
        browser.hijacked_once = browser.back_used = browser.wait_used = browser.submitted = false;
        rosie_strlcpy(browser.url, "https://shop.local/home", sizeof(browser.url));

        LhHostCtx h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));

        RosieAgentSnapshot sn;
        bool done = run_lh_mission(
            &h,
            "Click Express Checkout to proceed to shipping, fill Full Name with \"Ada Lovelace\" and City with \"London\", click Place Order, then read the confirmation and report the order ID.",
            22u, &sn
        );
        bool ok = done && browser.submitted && ci_has(browser.f1, "Ada") && ci_has(browser.f2, "London") &&
                  ci_has(sn.status_line, "ORD-9941");
        if (ok) passed++;
        grand_llm_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] LH-1 Drift Recovery + Multi-Page Checkout  steps=%2u  drifts=%u  back=%d  llm=%2d (%.2fs)  ans=\"%.48s\"\n",
               ok ? "PASS" : "FAIL", sn.step, sn.drift_recoveries, browser.back_used ? 1 : 0,
               h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
    }

    /* ---- TASK 2: 3-App Pipeline (Shell -> Terminal -> Multi-Field Bug Portal) ---- */
    {
        memset(&browser.f1, 0, sizeof(browser.f1));
        memset(&browser.f2, 0, sizeof(browser.f2));
        browser.scenario = 2; browser.page = 0; browser.foc1 = browser.foc2 = false;
        browser.submitted = false;
        rosie_strlcpy(browser.url, "https://bugs.local/new", sizeof(browser.url));

        LhHostCtx h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));
        rosie_strlcpy(h.term_text, "cargo build\nerror[E0512]: linker mismatch in audio_dsp.c (ticket TKT-309)\n", sizeof(h.term_text));

        RosieAgentSnapshot sn;
        bool done = run_lh_mission(
            &h,
            "Run shell `cat /tmp/rosie_lh_release.txt` to get the BUILD_ID, then focus kitty and READ_SCREEN to get the error code, then focus firefox, enter the BUILD_ID into Build ID and the error code into Error Code, click Submit Bug, and finish with the filed bug ID.",
            24u, &sn
        );
        bool ok = done && browser.submitted && ci_has(browser.f1, "BLD-7741") && ci_has(browser.f2, "E0512");
        if (ok) passed++;
        grand_llm_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] LH-2 3-App Shell->Term->Bug Portal        steps=%2u  facts=%2u  f1=%-10s f2=%-6s llm=%2d (%.2fs)\n",
               ok ? "PASS" : "FAIL", sn.step, sn.ledger_facts, browser.f1, browser.f2,
               h.llm_calls, h.total_llm_ms / 1000.0);
    }

    /* ---- TASK 3: Multi-Page SaaS Onboarding (Modal -> Login -> Tab -> API Key Readout) ---- */
    {
        memset(&browser.f1, 0, sizeof(browser.f1));
        memset(&browser.f2, 0, sizeof(browser.f2));
        browser.scenario = 3; browser.page = 0; browser.foc1 = browser.foc2 = false;
        browser.key_generated = false;
        rosie_strlcpy(browser.url, "https://cloud.local/", sizeof(browser.url));

        LhHostCtx h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));

        RosieAgentSnapshot sn;
        bool done = run_lh_mission(
            &h,
            "Accept All Cookies, sign in with Email \"dev@rosie.local\" and Workspace \"prod-eu\", open the API Keys tab, click Generate Key, and report the generated key.",
            24u, &sn
        );
        bool ok = done && browser.key_generated && ci_has(browser.f1, "dev@rosie.local") &&
                  ci_has(browser.f2, "prod-eu") && ci_has(sn.status_line, "KEY-8824-LIVE");
        if (ok) passed++;
        grand_llm_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] LH-3 4-Page SaaS Onboarding + API Key     steps=%2u  facts=%2u  llm=%2d (%.2fs)  ans=\"%.48s\"\n",
               ok ? "PASS" : "FAIL", sn.step, sn.ledger_facts, h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
    }

    /* ---- TASK 4: Stateful Tab Navigation + Security Lock ---- */
    {
        browser.scenario = 4; browser.page = 0; browser.locked = false;
        rosie_strlcpy(browser.url, "https://settings.local/general", sizeof(browser.url));

        LhHostCtx h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));

        RosieAgentSnapshot sn;
        bool done = run_lh_mission(
            &h,
            "Navigate to the Security tab in settings, click Enable Telemetry Lock, verify Telemetry Lock Enabled, and finish.",
            16u, &sn
        );
        bool ok = done && browser.locked;
        if (ok) passed++;
        grand_llm_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] LH-4 Settings Security Lock Workflow       steps=%2u  cycles=%u  llm=%2d (%.2fs)  ans=\"%.48s\"\n",
               ok ? "PASS" : "FAIL", sn.step, sn.cycle_breaks, h.llm_calls, h.total_llm_ms / 1000.0, sn.status_line);
    }

    /* ---- TASK 5: 8-Milestone Full Release Pipeline Marathon ---- */
    {
        memset(&browser.f1, 0, sizeof(browser.f1));
        memset(&browser.f2, 0, sizeof(browser.f2));
        browser.scenario = 5; browser.page = 0; browser.foc1 = browser.foc2 = false;
        browser.notice_dismissed = false; browser.submitted = false;
        rosie_strlcpy(browser.url, "about:blank", sizeof(browser.url));

        LhHostCtx h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.bridge = br; h.browser = &browser;
        rosie_strlcpy(h.active_app, "firefox", sizeof(h.active_app));
        rosie_strlcpy(h.workspace, "1", sizeof(h.workspace));

        RosieAgentSnapshot sn;
        bool done = run_lh_mission(
            &h,
            "Switch to workspace 3, run shell `echo REL-2026-09` to get the release code, open https://deploy.local/start, click Dismiss Notice, click Start Pipeline, enter the release code into Release Code and \"canary\" into Target Ring, click Launch Canary, read the status and finish with the release code.",
            28u, &sn
        );
        bool ok = done && strcmp(h.workspace, "3") == 0 && browser.notice_dismissed && browser.submitted &&
                  ci_has(browser.f1, "REL-2026-09") && ci_has(browser.f2, "canary") &&
                  ci_has(sn.status_line, "REL-2026-09");
        if (ok) passed++;
        grand_llm_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] LH-5 8-Milestone Full Release Marathon     steps=%2u  facts=%2u  ws=%s f1=%-11s f2=%-6s llm=%2d (%.2fs)\n",
               ok ? "PASS" : "FAIL", sn.step, sn.ledger_facts, h.workspace, browser.f1, browser.f2,
               h.llm_calls, h.total_llm_ms / 1000.0);
    }

    remove("/tmp/rosie_lh_release.txt");
    browser.stop = true;
    pthread_join(bth, NULL);
    rosie_cu_bridge_stop(br);
    rosie_config_clear(&cfg);

    printf("--------------------------------------------------------------------------\n");
    printf("  REAL GEMMA 4 E4B LONG-HORIZON RESULT: %d/%d (%.1f%%) | %d LLM calls | %.2fs (%.0f ms/call)\n",
           passed, total, 100.0 * (double)passed / (double)total,
           grand_calls, grand_llm_ms / 1000.0,
           grand_calls > 0 ? (grand_llm_ms / (double)grand_calls) : 0.0);
    printf("==========================================================================\n");
    return (passed >= 4) ? 0 : 1;
}
