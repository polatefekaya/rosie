/* Pure C17 Universal Chromium DevTools Protocol (CDP) Bridge Implementation. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "core/rosie_cu_cdp.h"
#include "core/rosie_base.h"
#include "core/rosie_cu_bridge.h"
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

struct RosieCuCdp {
    RosieSocket   fd;
    RosieWsReader reader;
    uint16_t      port;
    uint32_t      next_id;
    bool          connected;
};

static bool cdp_send_all(RosieSocket fd, const uint8_t *buf, size_t len) {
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

bool rosie_cu_cdp_parse_ws_path(const char *json_list, char *path_out, size_t path_cap) {
    if (!json_list || !path_out || path_cap == 0u) return false;
    path_out[0] = '\0';
    const char *p = strstr(json_list, "\"webSocketDebuggerUrl\"");
    if (!p) return false;
    p = strstr(p, "ws://");
    if (!p) return false;
    p += 5;
    const char *slash = strchr(p, '/');
    if (!slash) return false;
    size_t k = 0u;
    while (slash[k] && slash[k] != '"' && k + 1u < path_cap) {
        path_out[k] = slash[k];
        k++;
    }
    path_out[k] = '\0';
    return path_out[0] == '/';
}

static bool cdp_discover_ws_path(uint16_t port, char *path_out, size_t path_cap, int timeout_ms) {
    RosieSocket fd = rosie_sock_connect("127.0.0.1", (int)port, timeout_ms);
    if (fd == ROSIE_INVALID_SOCKET) return false;
    char req[192];
    snprintf(req, sizeof(req),
             "GET /json/list HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nConnection: close\r\n\r\n", port);
    if (!cdp_send_all(fd, (const uint8_t *)req, strlen(req))) {
        rosie_sock_close(fd);
        return false;
    }
    char resp[8192];
    size_t rlen = 0u;
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)(timeout_ms > 0 ? timeout_ms : 1500) * 1000LL;
    while (rlen + 1u < sizeof(resp) && rosie_time_monotonic_us() < deadline) {
        if (!rosie_sock_wait_io(fd, true, false, 150)) break;
#ifdef _WIN32
        int n = recv(fd, resp + rlen, (int)(sizeof(resp) - 1u - rlen), 0);
#else
        ssize_t n = recv(fd, resp + rlen, sizeof(resp) - 1u - rlen, 0);
#endif
        if (n <= 0) break;
        rlen += (size_t)n;
    }
    resp[rlen] = '\0';
    rosie_sock_close(fd);
    return rosie_cu_cdp_parse_ws_path(resp, path_out, path_cap);
}

RosieCuCdp *rosie_cu_cdp_connect(uint16_t debug_port, int timeout_ms) {
    if (debug_port == 0u) return NULL;
    if (timeout_ms <= 0) timeout_ms = 2000;

    char ws_path[256] = "";
    if (!cdp_discover_ws_path(debug_port, ws_path, sizeof(ws_path), timeout_ms)) {
        return NULL;
    }
    RosieSocket fd = rosie_sock_connect("127.0.0.1", (int)debug_port, timeout_ms);
    if (fd == ROSIE_INVALID_SOCKET) return NULL;

    char hs[512];
    snprintf(hs, sizeof(hs),
             "GET %s HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\n"
             "Upgrade: websocket\r\n"
             "Connection: Upgrade\r\n"
             "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
             "Sec-WebSocket-Version: 13\r\n\r\n",
             ws_path, debug_port);
    if (!cdp_send_all(fd, (const uint8_t *)hs, strlen(hs))) {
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

    RosieCuCdp *cdp = (RosieCuCdp *)calloc(1u, sizeof(RosieCuCdp));
    if (!cdp) { rosie_sock_close(fd); return NULL; }
    cdp->fd        = fd;
    cdp->port      = debug_port;
    cdp->next_id   = 1u;
    cdp->connected = true;
    rosie_ws_reader_init(&cdp->reader, false);
    cdp->reader.allow_text = true;

    size_t hbytes = (size_t)(hend - hbuf) + 4u;
    if (hlen > hbytes) {
        (void)rosie_ws_reader_push(&cdp->reader, (const uint8_t *)(hbuf + hbytes), hlen - hbytes);
    }
    return cdp;
}

void rosie_cu_cdp_close(RosieCuCdp *cdp) {
    if (!cdp) return;
    cdp->connected = false;
    if (cdp->fd != ROSIE_INVALID_SOCKET) rosie_sock_close(cdp->fd);
    rosie_ws_reader_clear(&cdp->reader);
    free(cdp);
}

bool rosie_cu_cdp_connected(const RosieCuCdp *cdp) {
    return cdp && cdp->connected && cdp->fd != ROSIE_INVALID_SOCKET;
}

static bool cdp_rpc(RosieCuCdp *cdp, const char *method, const char *params_json,
                    char *resp_out, size_t resp_cap, int timeout_ms) {
    if (!rosie_cu_cdp_connected(cdp) || !method || !resp_out || resp_cap == 0u) return false;
    resp_out[0] = '\0';
    uint32_t id = cdp->next_id++;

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
    bool sent = (flen > 0u) && cdp_send_all(cdp->fd, frame, flen);
    free(frame);
    if (!sent) { cdp->connected = false; return false; }

    char id_pat1[32], id_pat2[32];
    snprintf(id_pat1, sizeof(id_pat1), "\"id\":%u", id);
    snprintf(id_pat2, sizeof(id_pat2), "\"id\": %u", id);

    int64_t deadline = rosie_time_monotonic_us() + (int64_t)(timeout_ms > 0 ? timeout_ms : 2000) * 1000LL;
    while (rosie_time_monotonic_us() < deadline) {
        RosieWsEvent ev = rosie_ws_reader_next(&cdp->reader);
        if (ev == ROSIE_WS_MSG_TEXT) {
            if (cdp->reader.msg_buf && cdp->reader.msg_len > 0u) {
                char *msg = rosie_strndup((const char *)cdp->reader.msg_buf, cdp->reader.msg_len);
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
            cdp->connected = false;
            return false;
        }
        if (!rosie_sock_wait_io(cdp->fd, true, false, 40)) continue;
        uint8_t tmp[4096];
#ifdef _WIN32
        int n = recv(cdp->fd, (char *)tmp, (int)sizeof(tmp), 0);
#else
        ssize_t n = recv(cdp->fd, tmp, sizeof(tmp), 0);
#endif
        if (n <= 0) { cdp->connected = false; return false; }
        (void)rosie_ws_reader_push(&cdp->reader, tmp, (size_t)n);
    }
    return false;
}

static bool cdp_extract_eval_value(const char *resp, char *out, size_t cap) {
    if (!resp || !out || cap == 0u) return false;
    out[0] = '\0';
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

bool rosie_cu_cdp_eval(RosieCuCdp *cdp, const char *js_expr,
                       char *out, size_t out_cap, int timeout_ms) {
    if (!cdp || !js_expr || !out || out_cap == 0u) return false;
    RosieStr params;
    rosie_str_init(&params, strlen(js_expr) + 96u);
    rosie_str_append(&params, "{\"returnByValue\":true,\"expression\":\"");
    rosie_json_append_escaped(&params, js_expr);
    rosie_str_append(&params, "\"}");

    char *resp = (char *)calloc(1u, 16384u);
    bool ok = resp && cdp_rpc(cdp, "Runtime.evaluate", params.data, resp, 16384u, timeout_ms) &&
              cdp_extract_eval_value(resp, out, out_cap);
    free(resp);
    rosie_str_clear(&params);
    return ok;
}

bool rosie_cu_cdp_observe(RosieCuCdp *cdp, RosieSceneGraph *scene_io, int timeout_ms) {
    if (!cdp || !scene_io) return false;
    static const char *const k_obs_js =
        "JSON.stringify((()=>{const els=[];let id=1;window.__rosieMap=new Map();"
        "const q='a,button,input,textarea,select,[role=button],[role=textbox],[contenteditable=true]';"
        "for(const el of document.querySelectorAll(q)){if(els.length>=48)break;const r=el.getBoundingClientRect();"
        "if(r.width<2||r.height<2)continue;const tag=el.tagName.toLowerCase();"
        "const role=(tag==='input'||tag==='textarea'||el.isContentEditable)?'input':(tag==='a'?'link':'button');"
        "const lbl=(el.getAttribute('aria-label')||el.placeholder||el.innerText||el.name||'').trim().slice(0,80);"
        "window.__rosieMap.set(id,el);"
        "els.push({id:id++,role,label:lbl,value:(el.value||'').slice(0,80),x:Math.round(r.x),y:Math.round(r.y),"
        "w:Math.round(r.width),h:Math.round(r.height),focused:document.activeElement===el,editable:role==='input'});}"
        "const ae=document.activeElement;const actEd=!!(ae&&(ae.tagName==='INPUT'||ae.tagName==='TEXTAREA'||ae.isContentEditable));"
        "return {ok:true,url:location.href,title:document.title,width:innerWidth,height:innerHeight,active_editable:actEd,elements:els};})())";

    char *val = (char *)calloc(1u, 12288u);
    bool ok = val && rosie_cu_cdp_eval(cdp, k_obs_js, val, 12288u, timeout_ms) &&
              rosie_cu_bridge_parse_observe_json(val, scene_io);
    free(val);
    return ok;
}

bool rosie_cu_cdp_click(RosieCuCdp *cdp, uint32_t elem_id, const char *label_hint, int timeout_ms) {
    RosieStr js;
    rosie_str_init(&js, 320u);
    rosie_str_append_fmt(&js,
        "(()=>{let el=window.__rosieMap&&window.__rosieMap.get(%u);"
        "if(!el&&'%s'){const h='%s'.toLowerCase();for(const [,v] of (window.__rosieMap||[]))"
        "{if(((v.getAttribute('aria-label')||v.innerText||v.placeholder||'').toLowerCase()).includes(h)){el=v;break;}}}"
        "if(!el)return 'false';el.focus();el.click();return 'true';})()",
        elem_id, (label_hint && *label_hint) ? label_hint : "", (label_hint && *label_hint) ? label_hint : "");
    char res[32] = "";
    bool ok = rosie_cu_cdp_eval(cdp, js.data, res, sizeof(res), timeout_ms) && strcmp(res, "true") == 0;
    rosie_str_clear(&js);
    return ok;
}

bool rosie_cu_cdp_type(RosieCuCdp *cdp, uint32_t elem_id, const char *text, bool submit, int timeout_ms) {
    if (!text) return false;
    RosieStr esc;
    rosie_str_init(&esc, strlen(text) + 16u);
    rosie_json_append_escaped(&esc, text);

    RosieStr js;
    rosie_str_init(&js, esc.len + 360u);
    rosie_str_append_fmt(&js,
        "(()=>{let el=(%u>0&&window.__rosieMap)?window.__rosieMap.get(%u):document.activeElement;"
        "if(!el)return 'false';el.focus();if('value' in el){el.value=\"%s\";"
        "el.dispatchEvent(new Event('input',{bubbles:true}));el.dispatchEvent(new Event('change',{bubbles:true}));}"
        "else if(el.isContentEditable){el.textContent=\"%s\";}"
        "%sreturn 'true';})()",
        elem_id, elem_id, esc.data ? esc.data : "", esc.data ? esc.data : "",
        submit ? "el.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true}));if(el.form)el.form.requestSubmit();" : "");
    char res[32] = "";
    bool ok = rosie_cu_cdp_eval(cdp, js.data, res, sizeof(res), timeout_ms) && strcmp(res, "true") == 0;
    rosie_str_clear(&js);
    rosie_str_clear(&esc);
    return ok;
}

bool rosie_cu_cdp_scroll(RosieCuCdp *cdp, int32_t dy, int timeout_ms) {
    char js[128], res[32] = "";
    snprintf(js, sizeof(js), "(()=>{window.scrollBy(0,%d);return 'true';})()", dy * 120);
    return rosie_cu_cdp_eval(cdp, js, res, sizeof(res), timeout_ms) && strcmp(res, "true") == 0;
}

bool rosie_cu_cdp_navigate(RosieCuCdp *cdp, const char *url, int timeout_ms) {
    if (!cdp || !url || !*url) return false;
    RosieStr params;
    rosie_str_init(&params, strlen(url) + 32u);
    rosie_str_append(&params, "{\"url\":\"");
    rosie_json_append_escaped(&params, url);
    rosie_str_append(&params, "\"}");
    char resp[512] = "";
    bool ok = cdp_rpc(cdp, "Page.navigate", params.data, resp, sizeof(resp), timeout_ms);
    rosie_str_clear(&params);
    return ok;
}

bool rosie_cu_cdp_back(RosieCuCdp *cdp, int timeout_ms) {
    char res[32] = "";
    return rosie_cu_cdp_eval(cdp, "(()=>{history.back();return 'true';})()", res, sizeof(res), timeout_ms) &&
           strcmp(res, "true") == 0;
}

bool rosie_cu_cdp_read_text(RosieCuCdp *cdp, char *out, size_t out_cap, int timeout_ms) {
    return rosie_cu_cdp_eval(cdp, "(document.body&&document.body.innerText||'').slice(0,4000)",
                             out, out_cap, timeout_ms) && out[0] != '\0';
}

/* ---------- RosieBridgeRegistry Provider Adapter ---------- */

static bool cdp_prov_ready(void *ctx) { return rosie_cu_cdp_connected((const RosieCuCdp *)ctx); }
static bool cdp_prov_observe(void *ctx, RosieSceneGraph *s, int to) { return rosie_cu_cdp_observe((RosieCuCdp *)ctx, s, to); }
static bool cdp_prov_read(void *ctx, char *out, size_t cap, int to) { return rosie_cu_cdp_read_text((RosieCuCdp *)ctx, out, cap, to); }

static bool cdp_prov_act(void *ctx, const char *op, uint32_t elem_id,
                         const char *arg1, const char *arg2, bool submit,
                         char *out, size_t out_cap, int to) {
    (void)arg2; (void)out; (void)out_cap;
    RosieCuCdp *cdp = (RosieCuCdp *)ctx;
    if (rosie_str_ieq(op, "click"))    return rosie_cu_cdp_click(cdp, elem_id, arg1, to);
    if (rosie_str_ieq(op, "type"))     return rosie_cu_cdp_type(cdp, elem_id, arg1, submit, to);
    if (rosie_str_ieq(op, "scroll"))   return rosie_cu_cdp_scroll(cdp, arg1 ? atoi(arg1) : 3, to);
    if (rosie_str_ieq(op, "navigate")) return rosie_cu_cdp_navigate(cdp, arg1, to);
    if (rosie_str_ieq(op, "back"))     return rosie_cu_cdp_back(cdp, to);
    return false;
}

bool rosie_cu_cdp_attach(RosieBridgeRegistry *reg, RosieCuCdp *cdp, const char *name, int priority) {
    if (!reg || !cdp) return false;
    RosieBridgeProvider prov;
    memset(&prov, 0, sizeof(prov));
    prov.name      = (name && *name) ? name : "cdp";
    prov.kind      = ROSIE_BR_KIND_CDP;
    prov.caps      = ROSIE_BR_CAP_OBSERVE | ROSIE_BR_CAP_ACT | ROSIE_BR_CAP_READ | ROSIE_BR_CAP_BACKGROUND;
    prov.priority  = priority;
    prov.ctx       = cdp;
    prov.is_ready  = cdp_prov_ready;
    prov.observe   = cdp_prov_observe;
    prov.read_text = cdp_prov_read;
    prov.act       = cdp_prov_act;
    return rosie_bridges_register(reg, &prov);
}
