/* Pure C17 W3C WebDriver BiDi Browser Bridge Implementation (Firefox / Zen / LibreWolf). */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "core/rosie_cu_bidi.h"
#include "core/rosie_base.h"
#include "core/rosie_cu_bridge.h"
#include "core/rosie_cu_cdp.h"
#include "core/rosie_tls.h"
#include "core/rosie_ws.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

struct RosieCuBidi {
    RosieSocket   fd;
    RosieWsReader reader;
    uint16_t      port;
    uint32_t      next_id;
    bool          connected;
    char          context_id[128];
};

static bool bidi_send_all(RosieSocket fd, const uint8_t *buf, size_t len) {
    size_t sent = 0u;
    while (sent < len) {
#ifdef _WIN32
        int rc = send(fd, (const char *)(buf + sent), (int)(len - sent), 0);
#else
        ssize_t rc = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
#endif
        if (rc <= 0) return false;
        sent += (size_t)rc;
    }
    return true;
}

bool rosie_cu_bidi_parse_context_id(const char *json, char *ctx_out, size_t ctx_cap) {
    if (!json || !ctx_out || ctx_cap == 0u) return false;
    ctx_out[0] = '\0';
    const char *p = strstr(json, "\"context\"");
    if (!p) return false;
    p += 9;
    while (*p && (*p == ' ' || *p == ':' || *p == '\t')) p++;
    if (*p != '"') return false;
    p++;
    size_t k = 0u;
    while (*p && *p != '"' && k + 1u < ctx_cap) {
        if (*p == '\\' && p[1]) p++;
        ctx_out[k++] = *p++;
    }
    ctx_out[k] = '\0';
    return ctx_out[0] != '\0';
}

bool rosie_cu_bidi_extract_eval_value(const char *resp, char *out, size_t cap) {
    if (!resp || !out || cap == 0u) return false;
    out[0] = '\0';
    /* Reject BiDi error/exception responses cleanly */
    if (strstr(resp, "\"type\":\"error\"") || strstr(resp, "\"type\": \"error\"") ||
        strstr(resp, "\"type\":\"exception\"") || strstr(resp, "\"type\": \"exception\"")) {
        return false;
    }
    const char *vp = strstr(resp, "\"value\"");
    if (!vp) return false;
    vp += 7;
    while (*vp && (*vp == ' ' || *vp == ':' || *vp == '\t')) vp++;
    if (*vp == '"') {
        vp++;
        size_t k = 0u;
        while (*vp && *vp != '"' && k + 1u < cap) {
            if (*vp == '\\' && vp[1]) {
                vp++;
                if (*vp == 'n') out[k++] = '\n';
                else if (*vp == 't') out[k++] = ' ';
                else if (*vp == 'r') { vp++; continue; }
                else out[k++] = *vp;
            } else {
                out[k++] = *vp;
            }
            vp++;
        }
        out[k] = '\0';
        return true;
    }
    if (strncmp(vp, "true", 4) == 0)  { rosie_strlcpy(out, "true", cap); return true; }
    if (strncmp(vp, "false", 5) == 0) { rosie_strlcpy(out, "false", cap); return true; }
    return false;
}

static bool bidi_rpc(RosieCuBidi *bidi, const char *method, const char *params_json,
                     char *resp_out, size_t resp_cap, int timeout_ms) {
    if (!bidi || !bidi->connected || bidi->fd == ROSIE_INVALID_SOCKET ||
        !method || !resp_out || resp_cap == 0u) return false;
    resp_out[0] = '\0';
    uint32_t id = bidi->next_id++;

    RosieStr req;
    rosie_str_init(&req, 512u);
    rosie_str_append_fmt(&req, "{\"id\":%u,\"method\":\"%s\",\"params\":%s}",
                         id, method, (params_json && *params_json) ? params_json : "{}");

    size_t fcap = req.len + 16u;
    uint8_t *frame = (uint8_t *)malloc(fcap);
    if (!frame) { rosie_str_clear(&req); return false; }
    size_t flen = rosie_ws_encode_frame(frame, fcap, ROSIE_WS_OP_TEXT, true,
                                        (const uint8_t *)req.data, req.len);
    rosie_str_clear(&req);
    bool sent = (flen > 0u) && bidi_send_all(bidi->fd, frame, flen);
    free(frame);
    if (!sent) { bidi->connected = false; return false; }

    char id_pat1[32], id_pat2[32];
    snprintf(id_pat1, sizeof(id_pat1), "\"id\":%u", id);
    snprintf(id_pat2, sizeof(id_pat2), "\"id\": %u", id);

    int64_t deadline = rosie_time_monotonic_us() + (int64_t)(timeout_ms > 0 ? timeout_ms : 2500) * 1000LL;
    while (rosie_time_monotonic_us() < deadline) {
        RosieWsEvent ev = rosie_ws_reader_next(&bidi->reader);
        if (ev == ROSIE_WS_MSG_TEXT) {
            if (bidi->reader.msg_buf && bidi->reader.msg_len > 0u) {
                char *msg = rosie_strndup((const char *)bidi->reader.msg_buf, bidi->reader.msg_len);
                bool match = msg && (strstr(msg, id_pat1) || strstr(msg, id_pat2));
                if (match) {
                    rosie_strlcpy(resp_out, msg, resp_cap);
                    free(msg);
                    return true;
                }
                free(msg);
            }
            continue;
        }
        if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) {
            bidi->connected = false;
            return false;
        }
        if (!rosie_sock_wait_io(bidi->fd, true, false, 40)) continue;
        uint8_t tmp[4096];
#ifdef _WIN32
        int n = recv(bidi->fd, (char *)tmp, (int)sizeof(tmp), 0);
#else
        ssize_t n = recv(bidi->fd, tmp, sizeof(tmp), 0);
#endif
        if (n <= 0) { bidi->connected = false; return false; }
        (void)rosie_ws_reader_push(&bidi->reader, tmp, (size_t)n);
    }
    return false;
}

RosieCuBidi *rosie_cu_bidi_connect(uint16_t debug_port, int timeout_ms) {
    if (debug_port == 0u) return NULL;
    if (timeout_ms <= 0) timeout_ms = 3000;

    RosieSocket fd = rosie_sock_connect("127.0.0.1", (int)debug_port, timeout_ms);
    if (fd == ROSIE_INVALID_SOCKET) return NULL;

    char hs[512];
    snprintf(hs, sizeof(hs),
             "GET /session HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\n"
             "Upgrade: websocket\r\n"
             "Connection: Upgrade\r\n"
             "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
             "Sec-WebSocket-Version: 13\r\n\r\n",
             debug_port);
    if (!bidi_send_all(fd, (const uint8_t *)hs, strlen(hs))) {
        rosie_sock_close(fd);
        return NULL;
    }

    char hbuf[2048];
    size_t hlen = 0u;
    char *hend = NULL;
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000LL;
    while (!hend && hlen + 1u < sizeof(hbuf) && rosie_time_monotonic_us() < deadline) {
        if (!rosie_sock_wait_io(fd, true, false, 150)) continue;
#ifdef _WIN32
        int n = recv(fd, hbuf + hlen, (int)(sizeof(hbuf) - 1u - hlen), 0);
#else
        ssize_t n = recv(fd, hbuf + hlen, sizeof(hbuf) - 1u - hlen, 0);
#endif
        if (n <= 0) break;
        hlen += (size_t)n;
        hbuf[hlen] = '\0';
        hend = strstr(hbuf, "\r\n\r\n");
    }
    if (!hend || !strstr(hbuf, "101")) {
        rosie_sock_close(fd);
        return NULL;
    }

    RosieCuBidi *bidi = (RosieCuBidi *)calloc(1u, sizeof(RosieCuBidi));
    if (!bidi) { rosie_sock_close(fd); return NULL; }
    bidi->fd        = fd;
    bidi->port      = debug_port;
    bidi->next_id   = 1u;
    bidi->connected = true;
    rosie_ws_reader_init(&bidi->reader, false);
    bidi->reader.allow_text = true;

    size_t hbytes = (size_t)(hend - hbuf) + 4u;
    if (hlen > hbytes) {
        (void)rosie_ws_reader_push(&bidi->reader, (const uint8_t *)(hbuf + hbytes), hlen - hbytes);
    }

    /* 1. W3C BiDi session.new */
    char resp[4096] = "";
    if (!bidi_rpc(bidi, "session.new", "{\"capabilities\":{}}", resp, sizeof(resp), timeout_ms) ||
        !strstr(resp, "\"success\"")) {
        rosie_cu_bidi_close(bidi);
        return NULL;
    }

    /* 2. Prefer an existing http(s) tab if open; otherwise open a fresh content tab! */
    if (bidi_rpc(bidi, "browsingContext.getTree", "{}", resp, sizeof(resp), timeout_ms) &&
        strstr(resp, "http") != NULL &&
        rosie_cu_bidi_parse_context_id(resp, bidi->context_id, sizeof(bidi->context_id))) {
        return bidi;
    }
    if (bidi_rpc(bidi, "browsingContext.create", "{\"type\":\"tab\"}", resp, sizeof(resp), timeout_ms) &&
        rosie_cu_bidi_parse_context_id(resp, bidi->context_id, sizeof(bidi->context_id))) {
        /* Set consistent 1280x800 viewport on newly created tab when supported */
        char vp[256];
        snprintf(vp, sizeof(vp), "{\"context\":\"%s\",\"viewport\":{\"width\":1280,\"height\":800}}",
                 bidi->context_id);
        (void)bidi_rpc(bidi, "browsingContext.setViewport", vp, resp, sizeof(resp), 1000);
        return bidi;
    }
    /* Fallback: use whatever default context exists in getTree */
    if (bidi_rpc(bidi, "browsingContext.getTree", "{}", resp, sizeof(resp), timeout_ms) &&
        rosie_cu_bidi_parse_context_id(resp, bidi->context_id, sizeof(bidi->context_id))) {
        return bidi;
    }

    rosie_cu_bidi_close(bidi);
    return NULL;
}

void rosie_cu_bidi_close(RosieCuBidi *bidi) {
    if (!bidi) return;
    bidi->connected = false;
    if (bidi->fd != ROSIE_INVALID_SOCKET) rosie_sock_close(bidi->fd);
    rosie_ws_reader_clear(&bidi->reader);
    free(bidi);
}

bool rosie_cu_bidi_connected(const RosieCuBidi *bidi) {
    return bidi && bidi->connected && bidi->fd != ROSIE_INVALID_SOCKET && bidi->context_id[0] != '\0';
}

const char *rosie_cu_bidi_context_id(const RosieCuBidi *bidi) {
    return bidi ? bidi->context_id : "";
}

bool rosie_cu_bidi_eval(RosieCuBidi *bidi, const char *js_expr,
                        char *out, size_t out_cap, int timeout_ms) {
    if (!rosie_cu_bidi_connected(bidi) || !js_expr || !out || out_cap == 0u) return false;
    RosieStr params;
    rosie_str_init(&params, strlen(js_expr) + 192u);
    rosie_str_append(&params, "{\"expression\":\"");
    rosie_json_append_escaped(&params, js_expr);
    rosie_str_append_fmt(&params, "\",\"target\":{\"context\":\"%s\"},\"awaitPromise\":false}",
                         bidi->context_id);

    char *resp = (char *)calloc(1u, 65536u);
    bool ok = resp && bidi_rpc(bidi, "script.evaluate", params.data, resp, 65536u, timeout_ms) &&
              rosie_cu_bidi_extract_eval_value(resp, out, out_cap);
    free(resp);
    rosie_str_clear(&params);
    return ok;
}

bool rosie_cu_bidi_observe(RosieCuBidi *bidi, RosieSceneGraph *scene_io, int timeout_ms) {
    if (!bidi || !scene_io) return false;
    char *val = (char *)calloc(1u, 32768u);
    bool ok = val && rosie_cu_bidi_eval(bidi, rosie_cu_dom_observe_js(), val, 32768u, timeout_ms) &&
              rosie_cu_bridge_parse_observe_json(val, scene_io);
    free(val);
    return ok;
}

bool rosie_cu_bidi_click(RosieCuBidi *bidi, uint32_t elem_id, const char *label_hint, int timeout_ms) {
    RosieStr js;
    rosie_str_init(&js, 400u);
    rosie_cu_dom_build_click_js(&js, elem_id, label_hint);
    char res[32] = "";
    bool ok = rosie_cu_bidi_eval(bidi, js.data, res, sizeof(res), timeout_ms) && strcmp(res, "true") == 0;
    rosie_str_clear(&js);
    return ok;
}

bool rosie_cu_bidi_type(RosieCuBidi *bidi, uint32_t elem_id, const char *text, bool submit, int timeout_ms) {
    if (!text) return false;
    RosieStr js;
    rosie_str_init(&js, strlen(text) * 3u + 680u);
    rosie_cu_dom_build_type_js(&js, elem_id, text, submit);
    char res[32] = "";
    bool ok = rosie_cu_bidi_eval(bidi, js.data, res, sizeof(res), timeout_ms) && strcmp(res, "true") == 0;
    rosie_str_clear(&js);
    return ok;
}

bool rosie_cu_bidi_scroll(RosieCuBidi *bidi, int32_t dy, int timeout_ms) {
    char js[128], res[32] = "";
    snprintf(js, sizeof(js), "(()=>{window.scrollBy(0,%d);return 'true';})()", dy * 180);
    return rosie_cu_bidi_eval(bidi, js, res, sizeof(res), timeout_ms) && strcmp(res, "true") == 0;
}

bool rosie_cu_bidi_navigate(RosieCuBidi *bidi, const char *url, int timeout_ms) {
    if (!rosie_cu_bidi_connected(bidi) || !url || !*url) return false;
    RosieStr params;
    rosie_str_init(&params, strlen(url) + 192u);
    rosie_str_append_fmt(&params, "{\"context\":\"%s\",\"url\":\"", bidi->context_id);
    rosie_json_append_escaped(&params, url);
    rosie_str_append(&params, "\",\"wait\":\"complete\"}");
    char resp[1024] = "";
    bool ok = bidi_rpc(bidi, "browsingContext.navigate", params.data, resp, sizeof(resp), timeout_ms) &&
              strstr(resp, "\"success\"") != NULL;
    rosie_str_clear(&params);
    return ok;
}

bool rosie_cu_bidi_back(RosieCuBidi *bidi, int timeout_ms) {
    if (!rosie_cu_bidi_connected(bidi)) return false;
    char params[256], resp[512] = "";
    snprintf(params, sizeof(params), "{\"context\":\"%s\",\"delta\":-1}", bidi->context_id);
    return bidi_rpc(bidi, "browsingContext.traverseHistory", params, resp, sizeof(resp), timeout_ms) &&
           strstr(resp, "\"success\"") != NULL;
}

bool rosie_cu_bidi_read_text(RosieCuBidi *bidi, char *out, size_t out_cap, int timeout_ms) {
    return rosie_cu_bidi_eval(bidi, rosie_cu_dom_read_js(), out, out_cap, timeout_ms) && out[0] != '\0';
}

/* ---------- RosieBridgeRegistry Provider Adapter ---------- */

static bool bidi_prov_ready(void *ctx) { return rosie_cu_bidi_connected((const RosieCuBidi *)ctx); }
static bool bidi_prov_observe(void *ctx, RosieSceneGraph *s, int to) { return rosie_cu_bidi_observe((RosieCuBidi *)ctx, s, to); }
static bool bidi_prov_read(void *ctx, char *out, size_t cap, int to) { return rosie_cu_bidi_read_text((RosieCuBidi *)ctx, out, cap, to); }

static bool bidi_prov_act(void *ctx, const char *op, uint32_t elem_id,
                          const char *arg1, const char *arg2, bool submit,
                          char *out, size_t out_cap, int to) {
    (void)arg2; (void)out; (void)out_cap;
    RosieCuBidi *bidi = (RosieCuBidi *)ctx;
    if (rosie_str_ieq(op, "click"))    return rosie_cu_bidi_click(bidi, elem_id, arg1, to);
    if (rosie_str_ieq(op, "type"))     return rosie_cu_bidi_type(bidi, elem_id, arg1, submit, to);
    if (rosie_str_ieq(op, "scroll"))   return rosie_cu_bidi_scroll(bidi, arg1 ? atoi(arg1) : 3, to);
    if (rosie_str_ieq(op, "navigate")) return rosie_cu_bidi_navigate(bidi, arg1, to);
    if (rosie_str_ieq(op, "back"))     return rosie_cu_bidi_back(bidi, to);
    return false;
}

bool rosie_cu_bidi_attach(RosieBridgeRegistry *reg, RosieCuBidi *bidi, const char *name, int priority) {
    if (!reg || !bidi) return false;
    RosieBridgeProvider prov;
    memset(&prov, 0, sizeof(prov));
    prov.name      = (name && *name) ? name : "firefox_bidi";
    prov.kind      = ROSIE_BR_KIND_CDP; /* direct browser protocol peer to CDP */
    prov.caps      = ROSIE_BR_CAP_OBSERVE | ROSIE_BR_CAP_ACT | ROSIE_BR_CAP_READ | ROSIE_BR_CAP_BACKGROUND;
    prov.priority  = priority;
    prov.ctx       = bidi;
    prov.is_ready  = bidi_prov_ready;
    prov.observe   = bidi_prov_observe;
    prov.read_text = bidi_prov_read;
    prov.act       = bidi_prov_act;
    return rosie_bridges_register(reg, &prov);
}
