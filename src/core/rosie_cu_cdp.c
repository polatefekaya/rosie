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

    /* Prefer a top-level "page" target over service workers / iframes in Chromium /json/list. */
    const char *best_url = NULL;
    const char *first_url = NULL;
    const char *cur = json_list;
    while ((cur = strstr(cur, "\"webSocketDebuggerUrl\"")) != NULL) {
        if (!first_url) first_url = cur;
        /* Inspect enclosing JSON object window around this key for `"type": "page"`. */
        const char *obj_lo = cur;
        while (obj_lo > json_list && *obj_lo != '{') obj_lo--;
        const char *obj_hi = strchr(cur, '}');
        size_t span = obj_hi ? (size_t)(obj_hi - obj_lo) : strlen(obj_lo);
        if (span > 0u && span < 4096u) {
            char tmp[4096];
            memcpy(tmp, obj_lo, span);
            tmp[span] = '\0';
            if (strstr(tmp, "\"type\":\"page\"") || strstr(tmp, "\"type\": \"page\"")) {
                best_url = cur;
                break;
            }
        }
        cur += 22;
    }

    const char *p = best_url ? best_url : first_url;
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

    char *resp = (char *)calloc(1u, 65536u);
    bool ok = resp && cdp_rpc(cdp, "Runtime.evaluate", params.data, resp, 65536u, timeout_ms) &&
              cdp_extract_eval_value(resp, out, out_cap);
    free(resp);
    rosie_str_clear(&params);
    return ok;
}

const char *rosie_cu_dom_observe_js(void) {
    return
        "JSON.stringify((()=>{const els=[];let id=1;window.__rosieMap=new Map();"
        "const getLbl=(el)=>{const a=el.getAttribute('aria-label')||el.placeholder||'';"
        "if(a.trim())return a.trim();if(el.id){const lb=document.querySelector('label[for=\"'+CSS.escape(el.id)+'\"]');"
        "if(lb&&lb.innerText.trim())return lb.innerText.trim();}const pl=el.closest('label');"
        "if(pl&&pl.innerText.trim())return pl.innerText.trim();"
        "return (el.innerText||el.value||el.name||el.title||'').trim();};"
        "const q='a,button,input,textarea,select,[role=button],[role=textbox],[role=checkbox],[role=switch],[role=tab],[contenteditable=true],[role=alert],[role=status]';"
        "for(const el of document.querySelectorAll(q)){if(els.length>=48)break;"
        "if(el.disabled||el.closest('[hidden]'))continue;const cs=getComputedStyle(el);"
        "if(cs.display==='none'||cs.visibility==='hidden'||parseFloat(cs.opacity||'1')<=0.02)continue;"
        "const r=el.getBoundingClientRect();"
        "if(r.width<2||r.height<2||r.bottom<=0||r.top>=innerHeight||r.right<=0||r.left>=innerWidth)continue;"
        "const tag=el.tagName.toLowerCase();const typ=(el.getAttribute('type')||'text').toLowerCase();"
        "const ar=(el.getAttribute('role')||'').toLowerCase();"
        "let role='button',editable=false;"
        "if(ar==='alert'||ar==='status'){role='text';}"
        "else if(ar==='checkbox'||ar==='switch'||(tag==='input'&&(typ==='checkbox'||typ==='radio'))){role='checkbox';}"
        "else if(ar==='tab'){role='tab';}"
        "else if(tag==='textarea'||el.isContentEditable||ar==='textbox'||(tag==='input'&&!['button','submit','reset','checkbox','radio','hidden'].includes(typ))){role='input';editable=true;}"
        "else if(tag==='a'){role='link';}"
        "else if(tag==='select'){role='input';editable=true;}"
        "const lbl=getLbl(el).replace(/\\s+/g,' ').slice(0,96);"
        "if(!lbl&&role==='text')continue;"
        "window.__rosieMap.set(id,el);"
        "els.push({id:id++,role,label:lbl,value:(editable?(el.value||el.textContent||''):'').slice(0,80),"
        "x:Math.round(r.x),y:Math.round(r.y),w:Math.round(r.width),h:Math.round(r.height),"
        "focused:document.activeElement===el,editable,checked:!!el.checked});}"
        "const ae=document.activeElement;const aet=ae?ae.tagName.toLowerCase():'';"
        "const aety=ae?(ae.getAttribute('type')||'text').toLowerCase():'';"
        "const actEd=!!(ae&&(aet==='textarea'||ae.isContentEditable||(aet==='input'&&!['button','submit','reset','checkbox','radio','hidden'].includes(aety))));"
        "return {ok:true,url:location.href,title:document.title,width:innerWidth,height:innerHeight,active_editable:actEd,elements:els};})())";
}

const char *rosie_cu_dom_read_js(void) {
    return
        "(()=>{const full=(document.body&&document.body.innerText||'').trim();"
        "const maxY=Math.max(0,(document.documentElement.scrollHeight||0)-innerHeight);"
        "if(maxY<=40&&full.length<=2400)return full;"
        "const vis=[];const w=document.createTreeWalker(document.body,NodeFilter.SHOW_TEXT);let n;"
        "while((n=w.nextNode())){const t=(n.nodeValue||'').trim();if(!t)continue;"
        "const p=n.parentElement;if(!p)continue;const cs=getComputedStyle(p);"
        "if(cs.display==='none'||cs.visibility==='hidden')continue;"
        "const r=p.getBoundingClientRect();"
        "if(r.width>0&&r.height>0&&r.bottom>0&&r.top<innerHeight)vis.push(t);}"
        "const vt=vis.join(' ').replace(/\\s+/g,' ').trim();"
        "const hdr='[scroll '+Math.round(scrollY)+'/'+Math.round(maxY)+'px] ';"
        "return (hdr+(vt||full)).slice(0,3500);})()";
}

void rosie_cu_dom_build_click_js(RosieStr *out, uint32_t elem_id, const char *label_hint) {
    RosieStr hint_esc;
    rosie_str_init(&hint_esc, 64u);
    if (label_hint && *label_hint) rosie_json_append_escaped(&hint_esc, label_hint);
    rosie_str_append_fmt(out,
        "(()=>{let el=window.__rosieMap&&window.__rosieMap.get(%u);"
        "const h=\"%s\".toLowerCase();"
        "if(!el&&h){for(const [,v] of (window.__rosieMap||[]))"
        "{if(((v.getAttribute('aria-label')||v.innerText||v.placeholder||v.name||'').toLowerCase()).includes(h)){el=v;break;}}}"
        "if(!el||!el.isConnected)return 'false';"
        "el.scrollIntoView({block:'center',inline:'nearest'});el.focus();el.click();return 'true';})()",
        elem_id, hint_esc.data ? hint_esc.data : "");
    rosie_str_clear(&hint_esc);
}

void rosie_cu_dom_build_type_js(RosieStr *out, uint32_t elem_id, const char *text, bool submit) {
    RosieStr esc;
    rosie_str_init(&esc, (text ? strlen(text) : 0u) + 16u);
    if (text) rosie_json_append_escaped(&esc, text);
    rosie_str_append_fmt(out,
        "(()=>{let el=(%u>0&&window.__rosieMap)?window.__rosieMap.get(%u):document.activeElement;"
        "if(!el||!el.isConnected)return 'false';el.focus();"
        "if('value' in el){const proto=el.tagName==='TEXTAREA'?HTMLTextAreaElement.prototype:HTMLInputElement.prototype;"
        "const desc=Object.getOwnPropertyDescriptor(proto,'value');"
        "if(desc&&desc.set)desc.set.call(el,\"%s\");else el.value=\"%s\";"
        "el.dispatchEvent(new Event('input',{bubbles:true}));el.dispatchEvent(new Event('change',{bubbles:true}));}"
        "else if(el.isContentEditable){el.textContent=\"%s\";el.dispatchEvent(new Event('input',{bubbles:true}));}"
        "%sreturn 'true';})()",
        elem_id, elem_id,
        esc.data ? esc.data : "", esc.data ? esc.data : "", esc.data ? esc.data : "",
        submit ? "el.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',code:'Enter',keyCode:13,bubbles:true}));"
                 "el.dispatchEvent(new KeyboardEvent('keyup',{key:'Enter',code:'Enter',keyCode:13,bubbles:true}));"
                 "if(el.form)el.form.requestSubmit();" : "");
    rosie_str_clear(&esc);
}

bool rosie_cu_cdp_observe(RosieCuCdp *cdp, RosieSceneGraph *scene_io, int timeout_ms) {
    if (!cdp || !scene_io) return false;
    char *val = (char *)calloc(1u, 32768u);
    bool ok = val && rosie_cu_cdp_eval(cdp, rosie_cu_dom_observe_js(), val, 32768u, timeout_ms) &&
              rosie_cu_bridge_parse_observe_json(val, scene_io);
    free(val);
    return ok;
}

bool rosie_cu_cdp_click(RosieCuCdp *cdp, uint32_t elem_id, const char *label_hint, int timeout_ms) {
    RosieStr js;
    rosie_str_init(&js, 400u);
    rosie_cu_dom_build_click_js(&js, elem_id, label_hint);
    char res[32] = "";
    bool ok = rosie_cu_cdp_eval(cdp, js.data, res, sizeof(res), timeout_ms) && strcmp(res, "true") == 0;
    rosie_str_clear(&js);
    return ok;
}

bool rosie_cu_cdp_type(RosieCuCdp *cdp, uint32_t elem_id, const char *text, bool submit, int timeout_ms) {
    if (!text) return false;
    RosieStr js;
    rosie_str_init(&js, strlen(text) * 3u + 680u);
    rosie_cu_dom_build_type_js(&js, elem_id, text, submit);
    char res[32] = "";
    bool ok = rosie_cu_cdp_eval(cdp, js.data, res, sizeof(res), timeout_ms) && strcmp(res, "true") == 0;
    rosie_str_clear(&js);
    return ok;
}

bool rosie_cu_cdp_scroll(RosieCuCdp *cdp, int32_t dy, int timeout_ms) {
    char js[128], res[32] = "";
    snprintf(js, sizeof(js), "(()=>{window.scrollBy(0,%d);return 'true';})()", dy * 180);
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
    if (!ok) return false;
    /* Wait briefly for Chromium document.readyState === 'complete' so next observe sees the new DOM. */
    int64_t wait_until = rosie_time_monotonic_us() + 1500000LL;
    while (rosie_time_monotonic_us() < wait_until) {
        char st[32] = "";
        if (rosie_cu_cdp_eval(cdp, "document.readyState", st, sizeof(st), 400) &&
            strcmp(st, "complete") == 0) {
            break;
        }
        rosie_sleep_ms(30);
    }
    return true;
}

bool rosie_cu_cdp_back(RosieCuCdp *cdp, int timeout_ms) {
    char res[32] = "";
    return rosie_cu_cdp_eval(cdp, "(()=>{history.back();return 'true';})()", res, sizeof(res), timeout_ms) &&
           strcmp(res, "true") == 0;
}

bool rosie_cu_cdp_read_text(RosieCuCdp *cdp, char *out, size_t out_cap, int timeout_ms) {
    return rosie_cu_cdp_eval(cdp, rosie_cu_dom_read_js(), out, out_cap, timeout_ms) && out[0] != '\0';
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
