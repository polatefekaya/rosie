/* Pure C17 Universal Local Semantic UI Bridge Server Implementation. */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_cu_bridge.h"

#include "core/rosie_base.h"
#include "core/rosie_tls.h"
#include "core/rosie_ws.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <fcntl.h>
#include <io.h>
#include <winsock2.h>
#include <windows.h>
#else
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#endif

/* ---------- Portable Mutex / Cond / Thread Primitives ---------- */

typedef struct {
#ifdef _WIN32
    CRITICAL_SECTION cs;
    CONDITION_VARIABLE cv;
    HANDLE th;
#else
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    pthread_t       th;
#endif
    bool th_alive;
} BrSync;

static void br_sync_init(BrSync *s) {
    memset(s, 0, sizeof(*s));
#ifdef _WIN32
    InitializeCriticalSection(&s->cs);
    InitializeConditionVariable(&s->cv);
#else
    pthread_mutex_init(&s->mu, NULL);
    pthread_cond_init(&s->cv, NULL);
#endif
}

static void br_sync_destroy(BrSync *s) {
#ifdef _WIN32
    DeleteCriticalSection(&s->cs);
#else
    pthread_cond_destroy(&s->cv);
    pthread_mutex_destroy(&s->mu);
#endif
}

static void br_lock(BrSync *s) {
#ifdef _WIN32
    EnterCriticalSection(&s->cs);
#else
    pthread_mutex_lock(&s->mu);
#endif
}

static void br_unlock(BrSync *s) {
#ifdef _WIN32
    LeaveCriticalSection(&s->cs);
#else
    pthread_mutex_unlock(&s->mu);
#endif
}

static void br_broadcast(BrSync *s) {
#ifdef _WIN32
    WakeAllConditionVariable(&s->cv);
#else
    pthread_cond_broadcast(&s->cv);
#endif
}

static void br_wait_ms(BrSync *s, int ms) {
    if (ms <= 0) return;
#ifdef _WIN32
    (void)SleepConditionVariableCS(&s->cv, &s->cs, (DWORD)ms);
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec  += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    (void)pthread_cond_timedwait(&s->cv, &s->mu, &ts);
#endif
}

/* ---------- Portable Raw Socket Read/Write (Localhost Plain WS) ---------- */

static int br_sock_recv(RosieSocket fd, uint8_t *buf, size_t cap) {
#ifdef _WIN32
    int rc = recv((SOCKET)fd, (char *)buf, (int)cap, 0);
    if (rc < 0) {
        int e = WSAGetLastError();
        if (e == WSAEWOULDBLOCK) return -2;
        return -1;
    }
    return rc;
#else
    ssize_t rc = recv(fd, buf, cap, 0);
    if (rc < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return -2;
        return -1;
    }
    return (int)rc;
#endif
}

static bool br_sock_send_all(RosieSocket fd, const uint8_t *buf, size_t len, int timeout_ms) {
    size_t sent = 0u;
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    while (sent < len) {
#ifdef _WIN32
        int rc = send((SOCKET)fd, (const char *)(buf + sent), (int)(len - sent), 0);
        if (rc < 0) {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK) {
                int64_t rem = (deadline - rosie_time_monotonic_us()) / 1000;
                if (rem <= 0 || !rosie_sock_wait_io(fd, false, true, (int)rem)) return false;
                continue;
            }
            return false;
        }
#else
        ssize_t rc = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (rc < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                int64_t rem = (deadline - rosie_time_monotonic_us()) / 1000;
                if (rem <= 0 || !rosie_sock_wait_io(fd, false, true, (int)rem)) return false;
                continue;
            }
            return false;
        }
#endif
        if (rc == 0) return false;
        sent += (size_t)rc;
    }
    return true;
}

static bool br_ws_send_frame(RosieSocket fd, uint8_t opcode, const uint8_t *payload, size_t len) {
    size_t need = len + 16u;
    uint8_t stack_buf[1536];
    uint8_t *buf = (need <= sizeof(stack_buf)) ? stack_buf : (uint8_t *)malloc(need);
    if (!buf) return false;
    size_t flen = rosie_ws_encode_frame(buf, need, opcode, false, payload, len);
    bool ok = (flen > 0u) && br_sock_send_all(fd, buf, flen, 1500);
    if (buf != stack_buf) free(buf);
    return ok;
}

/* ---------- Minimal Zero-Dependency JSON Helpers ---------- */

static const char *json_skip_ws(const char *p) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

/* Find `"key":` at the current JSON object's top level (not descending into nested `{}`/`[]`). */
static const char *json_find_key_shallow(const char *obj, const char *key) {
    if (!obj || !key) return NULL;
    const char *p = json_skip_ws(obj);
    if (*p == '{') p++;
    size_t klen = strlen(key);
    int depth = 0;

    while (*p) {
        p = json_skip_ws(p);
        if (!*p) break;
        if (*p == '}') {
            if (depth == 0) return NULL;
            depth--;
            p++;
            continue;
        }
        if (*p == '{' || *p == '[') { depth++; p++; continue; }
        if (*p == ']') { if (depth > 0) depth--; p++; continue; }
        if (*p == '"') {
            const char *kstart = p + 1;
            p++;
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) p++;
                p++;
            }
            size_t got_len = (size_t)(p - kstart);
            if (*p == '"') p++;
            p = json_skip_ws(p);
            if (depth == 0 && *p == ':') {
                p = json_skip_ws(p + 1);
                if (got_len == klen && memcmp(kstart, key, klen) == 0) {
                    return p;
                }
            }
            continue;
        }
        p++;
    }
    return NULL;
}

static bool json_parse_string(const char *p, char *out, size_t out_cap) {
    if (!p || !out || out_cap == 0u) return false;
    out[0] = '\0';
    p = json_skip_ws(p);
    if (*p != '"') return false;
    p++;
    size_t o = 0u;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            char c = *p++;
            char put = c;
            if (c == 'n') put = '\n';
            else if (c == 'r') put = '\r';
            else if (c == 't') put = '\t';
            else if (c == 'u' && p[0] && p[1] && p[2] && p[3]) {
                unsigned code = 0u;
                for (int i = 0; i < 4; i++) {
                    char h = p[i];
                    code <<= 4;
                    if (h >= '0' && h <= '9') code |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') code |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') code |= (unsigned)(h - 'A' + 10);
                }
                p += 4;
                if (code >= 0x20u && code < 0x7Fu && o + 1u < out_cap) out[o++] = (char)code;
                continue;
            }
            if (o + 1u < out_cap) out[o++] = put;
        } else {
            if (o + 1u < out_cap) out[o++] = *p;
            p++;
        }
    }
    out[o] = '\0';
    return true;
}

static bool json_get_str(const char *obj, const char *key, char *out, size_t cap) {
    const char *v = json_find_key_shallow(obj, key);
    return v && json_parse_string(v, out, cap);
}

static bool json_get_int(const char *obj, const char *key, int64_t *out) {
    const char *v = json_find_key_shallow(obj, key);
    if (!v || !out) return false;
    if (!(*v == '-' || isdigit((unsigned char)*v))) return false;
    *out = strtoll(v, NULL, 10);
    return true;
}

static bool json_get_bool(const char *obj, const char *key, bool *out) {
    const char *v = json_find_key_shallow(obj, key);
    if (!v || !out) return false;
    if (strncmp(v, "true", 4) == 0)  { *out = true; return true; }
    if (strncmp(v, "false", 5) == 0) { *out = false; return true; }
    return false;
}

static RosieUiRole map_bridge_role(const char *r) {
    if (!r || !*r) return ROSIE_ROLE_UNKNOWN;
    if (rosie_str_ieq(r, "input") || rosie_str_ieq(r, "textbox") ||
        rosie_str_ieq(r, "searchbox") || rosie_str_ieq(r, "textarea")) return ROSIE_ROLE_TEXT_INPUT;
    if (rosie_str_ieq(r, "button"))   return ROSIE_ROLE_BUTTON;
    if (rosie_str_ieq(r, "link"))     return ROSIE_ROLE_LINK;
    if (rosie_str_ieq(r, "tab"))      return ROSIE_ROLE_TAB;
    if (rosie_str_ieq(r, "checkbox") || rosie_str_ieq(r, "switch") ||
        rosie_str_ieq(r, "radio"))    return ROSIE_ROLE_CHECKBOX;
    if (rosie_str_ieq(r, "menu") || rosie_str_ieq(r, "menuitem")) return ROSIE_ROLE_MENU_ITEM;
    if (rosie_str_ieq(r, "list") || rosie_str_ieq(r, "listitem") ||
        rosie_str_ieq(r, "option"))   return ROSIE_ROLE_LIST_ITEM;
    if (rosie_str_ieq(r, "image") || rosie_str_ieq(r, "img")) return ROSIE_ROLE_IMAGE;
    if (rosie_str_ieq(r, "text"))     return ROSIE_ROLE_TEXT_BLOCK;
    return ROSIE_ROLE_UNKNOWN;
}

static void ascii_lower_copy(const char *src, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    size_t i = 0u;
    if (src) {
        while (src[i] && i + 1u < cap) {
            unsigned char c = (unsigned char)src[i];
            out[i] = (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : (char)c;
            i++;
        }
    }
    out[i] = '\0';
}

static bool is_title_stopword(const char *tok, size_t len) {
    if (len < 3u) return true;
    static const char *const k_stop[] = {
        "the", "and", "for", "with", "from", "new", "tab", "page", "home", "http", "https", "www", "com", "org", "net"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_stop); i++) {
        if (strlen(k_stop[i]) == len && memcmp(tok, k_stop[i], len) == 0) return true;
    }
    return false;
}

static bool has_meaningful_token_overlap(const char *a, const char *b) {
    if (!a || !*a || !b || !*b) return false;
    const char *p = a;
    while (*p) {
        while (*p && !isalnum((unsigned char)*p)) p++;
        const char *start = p;
        while (*p && isalnum((unsigned char)*p)) p++;
        size_t len = (size_t)(p - start);
        if (len >= 3u && len < 64u && !is_title_stopword(start, len)) {
            char tok[64];
            memcpy(tok, start, len);
            tok[len] = '\0';
            if (strstr(b, tok) != NULL) return true;
        }
    }
    return false;
}

static void extract_url_primary_label(const char *url, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!url || !*url) return;
    const char *p = strstr(url, "://");
    p = p ? (p + 3) : url;
    if (strncmp(p, "www.", 4) == 0) p += 4;
    size_t n = 0u;
    while (p[n] && p[n] != '/' && p[n] != '?' && p[n] != '#' && p[n] != ':' && p[n] != '.' && n + 1u < cap) {
        unsigned char c = (unsigned char)p[n];
        out[n] = (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : (char)c;
        n++;
    }
    out[n] = '\0';
}

bool rosie_cu_bridge_matches_window(const char *win_app_id,
                                    const char *win_title,
                                    const char *bridge_host,
                                    const char *bridge_title,
                                    const char *bridge_url) {
    bool has_win = (win_app_id && *win_app_id) || (win_title && *win_title);
    if (!has_win) return true; /* Headless or unit-test scene with no OS window metadata */

    char app[128], wtitle[256], bhost[64], btitle[256], url_lbl[64];
    ascii_lower_copy(win_app_id, app, sizeof(app));
    ascii_lower_copy(win_title, wtitle, sizeof(wtitle));
    ascii_lower_copy(bridge_host, bhost, sizeof(bhost));
    ascii_lower_copy(bridge_title, btitle, sizeof(btitle));
    extract_url_primary_label(bridge_url, url_lbl, sizeof(url_lbl));

    /* 1) Host-family identity correlation (e.g. "firefox" in "org.mozilla.firefox" / "Mozilla Firefox") */
    bool host_match = false;
    if (bhost[0]) {
        if ((app[0] && (strstr(app, bhost) != NULL || (strlen(app) >= 3u && strstr(bhost, app) != NULL))) ||
            (wtitle[0] && strstr(wtitle, bhost) != NULL)) {
            host_match = true;
        }
    }
    if (host_match) return true;

    /* 2) Universal OS window-title <-> bridge document-title / primary-host correlation */
    bool title_match = false;
    if (wtitle[0] && btitle[0]) {
        if ((strlen(btitle) >= 3u && strstr(wtitle, btitle) != NULL) ||
            (strlen(wtitle) >= 3u && strstr(btitle, wtitle) != NULL) ||
            has_meaningful_token_overlap(btitle, wtitle)) {
            title_match = true;
        }
    }
    if (!title_match && wtitle[0] && strlen(url_lbl) >= 3u &&
        !is_title_stopword(url_lbl, strlen(url_lbl)) && strstr(wtitle, url_lbl) != NULL) {
        title_match = true;
    }

    /* If the bridge explicitly declared a host family that does NOT match the focused app/title,
     * reject unless the document titles genuinely correlate (guards against cross-browser poisoning). */
    if (bhost[0]) return title_match;

    /* Legacy/custom bridge client without `host`: reject when both titles exist and share zero overlap */
    if (strlen(wtitle) >= 4u && strlen(btitle) >= 4u) return title_match;
    return true;
}

/* Pure parser: populate `scene_io` from a bridge `observe` JSON payload. */
bool rosie_cu_bridge_parse_observe_json(const char *json, RosieSceneGraph *scene_io) {
    if (!json || !scene_io) return false;
    bool ok = false;
    if (!json_get_bool(json, "ok", &ok) || !ok) return false;

    char url[256] = "";
    char title[192] = "";
    char host[64] = "";
    (void)json_get_str(json, "url", url, sizeof(url));
    (void)json_get_str(json, "title", title, sizeof(title));
    (void)json_get_str(json, "host", host, sizeof(host));

    /* Universal cross-app guard: refuse to poison `scene_io` with DOM/URL from a different window! */
    if (!rosie_cu_bridge_matches_window(scene_io->app_id, scene_io->title, host, title, url)) {
        return false;
    }

    if (url[0]) {
        rosie_strlcpy(scene_io->url, url, sizeof(scene_io->url));
    }
    if (title[0]) {
        rosie_strlcpy(scene_io->title, title, sizeof(scene_io->title));
    }
    bool act_edit = false;
    if (json_get_bool(json, "active_editable", &act_edit)) {
        scene_io->active_editable = act_edit;
    }
    bool restricted = false;
    if (json_get_bool(json, "restricted", &restricted)) {
        scene_io->page_restricted = restricted;
    } else {
        scene_io->page_restricted = false;
    }

    int64_t vw = 0, vh = 0;
    if (json_get_int(json, "width", &vw) && vw > 0 && scene_io->width == 0) scene_io->width = (int32_t)vw;
    if (json_get_int(json, "height", &vh) && vh > 0 && scene_io->height == 0) scene_io->height = (int32_t)vh;

    /* Parse optional open browser `tabs[]` array so the agent can SWITCH_TAB deterministically! */
    scene_io->n_tabs = 0u;
    const char *tabs_arr = json_find_key_shallow(json, "tabs");
    if (tabs_arr && *tabs_arr == '[') {
        const char *tp = tabs_arr + 1;
        while (*tp && scene_io->n_tabs < ROSIE_SCENE_MAX_TABS) {
            tp = json_skip_ws(tp);
            if (*tp == ']' || !*tp) break;
            if (*tp == ',') { tp++; continue; }
            if (*tp != '{') { tp++; continue; }
            const char *ts = tp;
            int tdepth = 0;
            bool tin = false;
            while (*tp) {
                if (*tp == '"' && (tp == ts || tp[-1] != '\\')) tin = !tin;
                else if (!tin) {
                    if (*tp == '{') tdepth++;
                    else if (*tp == '}') {
                        tdepth--;
                        if (tdepth == 0) { tp++; break; }
                    }
                }
                tp++;
            }
            size_t tlen = (size_t)(tp - ts);
            if (tlen < 2u || tlen > 1024u) continue;
            char tbuf[1026];
            memcpy(tbuf, ts, tlen);
            tbuf[tlen] = '\0';
            RosieSceneTab *tb = &scene_io->tabs[scene_io->n_tabs];
            memset(tb, 0, sizeof(*tb));
            int64_t tid = 0;
            if (json_get_int(tbuf, "index", &tid) && tid > 0) tb->id = (uint32_t)tid;
            else if (json_get_int(tbuf, "id", &tid) && tid > 0) tb->id = (uint32_t)tid;
            else tb->id = scene_io->n_tabs + 1u;
            (void)json_get_bool(tbuf, "active", &tb->active);
            (void)json_get_str(tbuf, "title", tb->title, sizeof(tb->title));
            (void)json_get_str(tbuf, "url", tb->url, sizeof(tb->url));
            if (tb->title[0] || tb->url[0]) scene_io->n_tabs++;
        }
    }

    const char *elems = json_find_key_shallow(json, "elements");
    if (!elems || *elems != '[') {
        rosie_scene_finalize(scene_io, NULL, NULL);
        return true;
    }

    const char *p = elems + 1;
    while (*p) {
        p = json_skip_ws(p);
        if (*p == ']' || !*p) break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') { p++; continue; }

        /* Find matching closing `}` respecting strings */
        const char *obj_start = p;
        int depth = 0;
        bool in_str = false;
        while (*p) {
            if (*p == '"' && (p == obj_start || p[-1] != '\\')) in_str = !in_str;
            else if (!in_str) {
                if (*p == '{') depth++;
                else if (*p == '}') {
                    depth--;
                    if (depth == 0) { p++; break; }
                }
            }
            p++;
        }
        size_t olen = (size_t)(p - obj_start);
        if (olen < 2u || olen > 2048u) continue;
        char obuf[2050];
        memcpy(obuf, obj_start, olen);
        obuf[olen] = '\0';

        int64_t eid = 0, x = 0, y = 0, w = 0, h = 0;
        (void)json_get_int(obuf, "id", &eid);
        (void)json_get_int(obuf, "x", &x);
        (void)json_get_int(obuf, "y", &y);
        (void)json_get_int(obuf, "w", &w);
        (void)json_get_int(obuf, "h", &h);
        if (w <= 0) w = 16;
        if (h <= 0) h = 16;

        char role_s[32] = "";
        char label_s[128] = "";
        char val_s[128] = "";
        (void)json_get_str(obuf, "role", role_s, sizeof(role_s));
        (void)json_get_str(obuf, "label", label_s, sizeof(label_s));
        (void)json_get_str(obuf, "value", val_s, sizeof(val_s));
        bool focused = false, editable = false, checked = false, selected = false;
        (void)json_get_bool(obuf, "focused", &focused);
        (void)json_get_bool(obuf, "editable", &editable);
        (void)json_get_bool(obuf, "checked", &checked);
        (void)json_get_bool(obuf, "selected", &selected);

        RosieSceneNode cand;
        memset(&cand, 0, sizeof(cand));
        cand.bridge_elem_id = (eid > 0) ? (uint32_t)eid : 0u;
        cand.role           = map_bridge_role(role_s);
        cand.source_mask    = ROSIE_SRC_BRIDGE;
        cand.state_flags    = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED;
        if (focused)  cand.state_flags |= ROSIE_UI_STATE_FOCUSED;
        if (editable || cand.role == ROSIE_ROLE_TEXT_INPUT) {
            cand.state_flags |= ROSIE_UI_STATE_EDITABLE;
        }
        if (checked)  cand.state_flags |= ROSIE_UI_STATE_CHECKED;
        if (selected) cand.state_flags |= ROSIE_UI_STATE_SELECTED;
        if (focused && (cand.state_flags & ROSIE_UI_STATE_EDITABLE)) {
            scene_io->active_editable = true;
        }
        cand.rect.x     = (int32_t)x;
        cand.rect.y     = (int32_t)y;
        cand.rect.w     = (int32_t)w;
        cand.rect.h     = (int32_t)h;
        cand.confidence = 1.0f;
        rosie_strlcpy(cand.label, label_s, sizeof(cand.label));
        rosie_strlcpy(cand.value, val_s, sizeof(cand.value));

        (void)rosie_scene_upsert_node(scene_io, &cand, 0.70f);
    }

    rosie_scene_finalize(scene_io, NULL, NULL);
    return true;
}

/* ---------- Bridge Client Slot & Server State ---------- */

typedef struct {
    bool          active;
    bool          upgraded;
    RosieSocket   fd;
    char          hs_buf[8192];
    size_t        hs_len;
    RosieWsReader reader;
    uint64_t      last_active_us;
    char          host[64];
} BrClient;

struct RosieCuBridge {
    RosieSocket listen_fd;
    uint16_t    port;
    bool        stop_req;
    BrSync      sync;

    BrClient    clients[ROSIE_CU_BRIDGE_MAX_CLIENTS];
    uint32_t    next_req_id;

    /* Single in-flight synchronous RPC slot (serialized via rpc_busy) */
    bool        rpc_busy;
    bool        rpc_pending;
    bool        rpc_done;
    bool        rpc_ok;
    uint32_t    rpc_req_id;
    char       *rpc_req_json;
    char       *rpc_resp_json;
};

static void close_client(BrClient *c) {
    if (!c || !c->active) return;
    if (c->fd != ROSIE_INVALID_SOCKET) rosie_sock_close(c->fd);
    rosie_ws_reader_clear(&c->reader);
    memset(c, 0, sizeof(*c));
    c->fd = ROSIE_INVALID_SOCKET;
}

static bool extract_ws_key_header(const char *headers, char *out, size_t cap) {
    const char *p = headers;
    static const char k_name[] = "sec-websocket-key";
    size_t nlen = sizeof(k_name) - 1u;
    while (p && *p) {
        const char *eol = strstr(p, "\r\n");
        size_t llen = eol ? (size_t)(eol - p) : strlen(p);
        if (llen > nlen + 1u) {
            bool match = true;
            for (size_t i = 0u; i < nlen; i++) {
                if (tolower((unsigned char)p[i]) != k_name[i]) { match = false; break; }
            }
            if (match && p[nlen] == ':') {
                const char *val = p + nlen + 1u;
                size_t rem = llen - (nlen + 1u);
                while (rem > 0u && (*val == ' ' || *val == '\t')) { val++; rem--; }
                while (rem > 0u && (val[rem - 1u] == ' ' || val[rem - 1u] == '\t')) rem--;
                size_t cp = (rem < cap - 1u) ? rem : (cap - 1u);
                memcpy(out, val, cp);
                out[cp] = '\0';
                return cp > 0u;
            }
        }
        if (!eol) break;
        p = eol + 2;
    }
    return false;
}

static bool step_client_handshake(BrClient *c) {
    while (c->hs_len < sizeof(c->hs_buf) - 1u) {
        int rc = br_sock_recv(c->fd, (uint8_t *)(c->hs_buf + c->hs_len),
                              sizeof(c->hs_buf) - 1u - c->hs_len);
        if (rc == -2) {
            if (c->hs_len > 0u) {
                fprintf(stderr, "rosie-bridge: handshake waiting (fd=%d len=%zu b0=0x%02x b1=0x%02x head=\"%.80s\")\n",
                        (int)c->fd, c->hs_len,
                        (unsigned)(uint8_t)c->hs_buf[0],
                        c->hs_len > 1u ? (unsigned)(uint8_t)c->hs_buf[1] : 0u,
                        c->hs_buf);
                fflush(stderr);
            }
            return true; /* wait for more bytes */
        }
        if (rc <= 0) {
            fprintf(stderr, "rosie-bridge: handshake recv closed/err (fd=%d rc=%d len=%zu)\n",
                    (int)c->fd, rc, c->hs_len);
            fflush(stderr);
            return false;
        }
        c->hs_len += (size_t)rc;
        c->hs_buf[c->hs_len] = '\0';

        /* Reject TLS ClientHello (0x16 0x03) immediately instead of hanging waiting for \r\n\r\n */
        if (c->hs_len >= 2u && (uint8_t)c->hs_buf[0] == 0x16u && (uint8_t)c->hs_buf[1] == 0x03u) {
            fprintf(stderr, "rosie-bridge: rejected TLS ClientHello on plain ws:// port (fd=%d len=%zu)\n",
                    (int)c->fd, c->hs_len);
            fflush(stderr);
            return false;
        }

        char *end = strstr(c->hs_buf, "\r\n\r\n");
        if (!end) continue;

        size_t hdr_bytes = (size_t)(end - c->hs_buf) + 4u;
        *end = '\0';
        if (!rosie_str_starts_with(c->hs_buf, "GET ")) {
            fprintf(stderr, "rosie-bridge: handshake non-GET (fd=%d head=\"%.60s\")\n", (int)c->fd, c->hs_buf);
            fflush(stderr);
            return false;
        }

        char key[128] = "";
        if (!extract_ws_key_header(c->hs_buf, key, sizeof(key))) {
            fprintf(stderr, "rosie-bridge: handshake missing Sec-WebSocket-Key (fd=%d len=%zu)\n", (int)c->fd, hdr_bytes);
            fflush(stderr);
            return false;
        }
        char accept[64] = "";
        if (!rosie_ws_compute_accept(key, accept, sizeof(accept))) return false;

        char resp[256];
        int rlen = snprintf(
            resp, sizeof(resp),
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: %s\r\n\r\n",
            accept
        );
        if (rlen <= 0 || !br_sock_send_all(c->fd, (const uint8_t *)resp, (size_t)rlen, 1500)) {
            return false;
        }

        rosie_ws_reader_init(&c->reader, true);
        c->reader.allow_text = true;
        if (c->hs_len > hdr_bytes) {
            if (!rosie_ws_reader_push(&c->reader, (const uint8_t *)(c->hs_buf + hdr_bytes),
                                      c->hs_len - hdr_bytes)) {
                return false;
            }
        }
        c->upgraded = true;
        c->last_active_us = (uint64_t)rosie_time_monotonic_us();
        fprintf(stderr, "rosie-bridge: client upgraded to WebSocket (fd=%d hdr=%zu)\n", (int)c->fd, hdr_bytes);
        fflush(stderr);
        return true;
    }
    fprintf(stderr, "rosie-bridge: handshake overflow >%zu bytes (fd=%d)\n", sizeof(c->hs_buf), (int)c->fd);
    fflush(stderr);
    return false;
}

static void handle_client_message(RosieCuBridge *b, BrClient *c, const uint8_t *msg, size_t len) {
    if (!msg || len == 0u) return;
    char *txt = (char *)malloc(len + 1u);
    if (!txt) return;
    memcpy(txt, msg, len);
    txt[len] = '\0';
    c->last_active_us = (uint64_t)rosie_time_monotonic_us();

    char host_tok[64] = "";
    if (json_get_str(txt, "host", host_tok, sizeof(host_tok)) && host_tok[0]) {
        br_lock(&b->sync);
        rosie_strlcpy(c->host, host_tok, sizeof(c->host));
        br_unlock(&b->sync);
    }

    int64_t rid = 0;
    if (json_get_int(txt, "id", &rid) && rid > 0) {
        br_lock(&b->sync);
        if (b->rpc_busy && !b->rpc_done && b->rpc_req_id == (uint32_t)rid) {
            free(b->rpc_resp_json);
            b->rpc_resp_json = txt;
            txt = NULL;
            b->rpc_ok   = true;
            b->rpc_done = true;
            br_broadcast(&b->sync);
        }
        br_unlock(&b->sync);
    }
    free(txt);
}

static bool pump_client_ws(RosieCuBridge *b, BrClient *c) {
    uint8_t tmp[4096];
    for (int iter = 0; iter < 16; iter++) {
        int rc = br_sock_recv(c->fd, tmp, sizeof(tmp));
        if (rc > 0) {
            if (!rosie_ws_reader_push(&c->reader, tmp, (size_t)rc)) return false;
        } else if (rc == 0) {
            return false;
        } else if (rc == -2) {
            break;
        } else {
            return false;
        }
    }

    for (;;) {
        RosieWsEvent ev = rosie_ws_reader_next(&c->reader);
        if (ev == ROSIE_WS_MSG_NONE) return true;
        if (ev == ROSIE_WS_MSG_TEXT || ev == ROSIE_WS_MSG_BINARY) {
            handle_client_message(b, c, c->reader.msg_buf, c->reader.msg_len);
        } else if (ev == ROSIE_WS_MSG_PING) {
            (void)br_ws_send_frame(c->fd, ROSIE_WS_OP_PONG, c->reader.ctrl_buf, c->reader.ctrl_len);
        } else if (ev == ROSIE_WS_MSG_PONG) {
            c->last_active_us = (uint64_t)rosie_time_monotonic_us();
        } else {
            fprintf(stderr, "rosie-bridge: closing client (ws_ev=%d)\n", (int)ev);
            fflush(stderr);
            return false;
        }
    }
}

static int pick_best_client(const RosieCuBridge *b) {
    int best = -1;
    uint64_t best_ts = 0u;
    for (int i = 0; i < ROSIE_CU_BRIDGE_MAX_CLIENTS; i++) {
        if (b->clients[i].active && b->clients[i].upgraded) {
            if (best < 0 || b->clients[i].last_active_us >= best_ts) {
                best = i;
                best_ts = b->clients[i].last_active_us;
            }
        }
    }
    return best;
}

static void bridge_server_loop(RosieCuBridge *b) {
    for (;;) {
        br_lock(&b->sync);
        bool stopping = b->stop_req;
        char *send_json = NULL;
        if (b->rpc_pending && b->rpc_req_json) {
            send_json = b->rpc_req_json;
            b->rpc_req_json = NULL;
            b->rpc_pending = false;
        }
        bool has_inflight = b->rpc_busy && !b->rpc_done;
        br_unlock(&b->sync);

        if (stopping) {
            free(send_json);
            break;
        }

        /* Dispatch pending RPC to most recently active upgraded bridge client */
        if (send_json) {
            int idx = pick_best_client(b);
            bool sent = false;
            if (idx >= 0) {
                sent = br_ws_send_frame(b->clients[idx].fd, ROSIE_WS_OP_TEXT,
                                        (const uint8_t *)send_json, strlen(send_json));
                if (!sent) close_client(&b->clients[idx]);
            }
            free(send_json);
            if (!sent) {
                br_lock(&b->sync);
                if (b->rpc_busy && !b->rpc_done) {
                    b->rpc_ok   = false;
                    b->rpc_done = true;
                    br_broadcast(&b->sync);
                }
                br_unlock(&b->sync);
            }
        }

        /* Build poll set: listen_fd + active clients */
#ifdef _WIN32
        WSAPOLLFD pfds[1 + ROSIE_CU_BRIDGE_MAX_CLIENTS];
#else
        struct pollfd pfds[1 + ROSIE_CU_BRIDGE_MAX_CLIENTS];
#endif
        int slot_map[1 + ROSIE_CU_BRIDGE_MAX_CLIENTS];
        int nfds = 0;

        pfds[nfds].fd      = b->listen_fd;
        pfds[nfds].events  = POLLIN;
        pfds[nfds].revents = 0;
        slot_map[nfds++]   = -1;

        for (int i = 0; i < ROSIE_CU_BRIDGE_MAX_CLIENTS; i++) {
            if (!b->clients[i].active) continue;
            pfds[nfds].fd      = b->clients[i].fd;
            pfds[nfds].events  = POLLIN;
            pfds[nfds].revents = 0;
            slot_map[nfds++]   = i;
        }

        int wait_ms = has_inflight ? 15 : 80;
#ifdef _WIN32
        int prc = WSAPoll(pfds, (ULONG)nfds, wait_ms);
#else
        int prc = poll(pfds, (nfds_t)nfds, wait_ms);
#endif
        if (prc <= 0) continue;

        /* 1. Accept new localhost bridge connection */
        if (pfds[0].revents & POLLIN) {
            char peer[64] = "";
            RosieSocket cfd = rosie_sock_accept(b->listen_fd, peer, sizeof(peer));
            if (cfd != ROSIE_INVALID_SOCKET) {
                rosie_sock_set_nonblocking(cfd, true);
                int free_slot = -1;
                for (int i = 0; i < ROSIE_CU_BRIDGE_MAX_CLIENTS; i++) {
                    if (!b->clients[i].active) { free_slot = i; break; }
                }
                if (free_slot < 0) {
                    /* Evict oldest client */
                    int oldest = 0;
                    for (int i = 1; i < ROSIE_CU_BRIDGE_MAX_CLIENTS; i++) {
                        if (b->clients[i].last_active_us < b->clients[oldest].last_active_us) oldest = i;
                    }
                    close_client(&b->clients[oldest]);
                    free_slot = oldest;
                }
                BrClient *cl = &b->clients[free_slot];
                memset(cl, 0, sizeof(*cl));
                cl->active         = true;
                cl->upgraded       = false;
                cl->fd             = cfd;
                cl->last_active_us = (uint64_t)rosie_time_monotonic_us();
            }
        }

        /* 2. Pump client sockets */
        for (int k = 1; k < nfds; k++) {
            if (!pfds[k].revents) continue;
            int idx = slot_map[k];
            if (idx < 0 || !b->clients[idx].active) continue;
            BrClient *cl = &b->clients[idx];
            bool alive = true;
            if (pfds[k].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                alive = false;
            } else if (!cl->upgraded) {
                alive = step_client_handshake(cl);
                if (alive && cl->upgraded) {
                    /* Drain any frames pipelined right after the HTTP Upgrade request */
                    alive = pump_client_ws(b, cl);
                }
            } else {
                alive = pump_client_ws(b, cl);
            }
            if (!alive) {
                close_client(cl);
            }
        }
    }

    for (int i = 0; i < ROSIE_CU_BRIDGE_MAX_CLIENTS; i++) {
        close_client(&b->clients[i]);
    }
}

#ifdef _WIN32
static DWORD WINAPI bridge_thread_entry(LPVOID p) {
    bridge_server_loop((RosieCuBridge *)p);
    return 0;
}
#else
static void *bridge_thread_entry(void *p) {
    bridge_server_loop((RosieCuBridge *)p);
    return NULL;
}
#endif

/* ---------- Public Lifecycle & 6-Verb RPC API ---------- */

RosieCuBridge *rosie_cu_bridge_start(uint16_t port) {
    if (!rosie_net_init()) return NULL;

    int actual_port = 0;
    RosieSocket lfd = rosie_sock_listen("127.0.0.1", (int)port, &actual_port);
    if (lfd == ROSIE_INVALID_SOCKET) return NULL;
    rosie_sock_set_nonblocking(lfd, true);

    RosieCuBridge *b = (RosieCuBridge *)calloc(1u, sizeof(RosieCuBridge));
    if (!b) {
        rosie_sock_close(lfd);
        return NULL;
    }
    b->listen_fd   = lfd;
    b->port        = (uint16_t)actual_port;
    b->next_req_id = 1u;
    for (int i = 0; i < ROSIE_CU_BRIDGE_MAX_CLIENTS; i++) {
        b->clients[i].fd = ROSIE_INVALID_SOCKET;
    }
    br_sync_init(&b->sync);

#ifdef _WIN32
    b->sync.th = CreateThread(NULL, 0, bridge_thread_entry, b, 0, NULL);
    if (!b->sync.th) {
        br_sync_destroy(&b->sync);
        rosie_sock_close(lfd);
        free(b);
        return NULL;
    }
    b->sync.th_alive = true;
#else
    if (pthread_create(&b->sync.th, NULL, bridge_thread_entry, b) != 0) {
        br_sync_destroy(&b->sync);
        rosie_sock_close(lfd);
        free(b);
        return NULL;
    }
    b->sync.th_alive = true;
#endif
    return b;
}

void rosie_cu_bridge_stop(RosieCuBridge *b) {
    if (!b) return;
    br_lock(&b->sync);
    b->stop_req = true;
    if (b->rpc_busy && !b->rpc_done) {
        b->rpc_ok   = false;
        b->rpc_done = true;
    }
    br_broadcast(&b->sync);
    br_unlock(&b->sync);

    if (b->sync.th_alive) {
#ifdef _WIN32
        WaitForSingleObject(b->sync.th, INFINITE);
        CloseHandle(b->sync.th);
#else
        pthread_join(b->sync.th, NULL);
#endif
        b->sync.th_alive = false;
    }
    if (b->listen_fd != ROSIE_INVALID_SOCKET) {
        rosie_sock_close(b->listen_fd);
        b->listen_fd = ROSIE_INVALID_SOCKET;
    }
    free(b->rpc_req_json);
    free(b->rpc_resp_json);
    br_sync_destroy(&b->sync);
    free(b);
}

uint16_t rosie_cu_bridge_port(const RosieCuBridge *b) {
    return b ? b->port : 0u;
}

uint32_t rosie_cu_bridge_client_count(const RosieCuBridge *b) {
    if (!b) return 0u;
    uint32_t n = 0u;
    for (int i = 0; i < ROSIE_CU_BRIDGE_MAX_CLIENTS; i++) {
        if (b->clients[i].active && b->clients[i].upgraded) n++;
    }
    return n;
}

bool rosie_cu_bridge_connected(const RosieCuBridge *b) {
    return rosie_cu_bridge_client_count(b) > 0u;
}

bool rosie_cu_bridge_active_host(const RosieCuBridge *b, char *out, size_t out_cap) {
    if (!b || !out || out_cap == 0u) return false;
    out[0] = '\0';
    br_lock(&((RosieCuBridge *)b)->sync);
    int idx = pick_best_client(b);
    bool got = (idx >= 0 && b->clients[idx].host[0] != '\0');
    if (got) rosie_strlcpy(out, b->clients[idx].host, out_cap);
    br_unlock(&((RosieCuBridge *)b)->sync);
    return got;
}

static char *bridge_rpc_call(RosieCuBridge *b, const char *body_after_id, int timeout_ms) {
    if (!b || !body_after_id || !rosie_cu_bridge_connected(b)) return NULL;
    if (timeout_ms <= 0) timeout_ms = 1200;

    br_lock(&b->sync);
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    while (b->rpc_busy && !b->stop_req) {
        int64_t rem = (deadline - rosie_time_monotonic_us()) / 1000;
        if (rem <= 0) { br_unlock(&b->sync); return NULL; }
        br_wait_ms(&b->sync, (int)(rem > 50 ? 50 : rem));
    }
    if (b->stop_req) { br_unlock(&b->sync); return NULL; }

    uint32_t rid = b->next_req_id++;
    if (b->next_req_id == 0u) b->next_req_id = 1u;

    RosieStr req;
    rosie_str_init(&req, strlen(body_after_id) + 32u);
    rosie_str_append_fmt(&req, "{\"id\":%u,%s}", rid, body_after_id);

    free(b->rpc_req_json);
    free(b->rpc_resp_json);
    b->rpc_req_json  = rosie_str_take(&req);
    b->rpc_resp_json = NULL;
    b->rpc_req_id    = rid;
    b->rpc_busy      = true;
    b->rpc_pending   = true;
    b->rpc_done      = false;
    b->rpc_ok        = false;

    while (!b->rpc_done && !b->stop_req) {
        int64_t rem = (deadline - rosie_time_monotonic_us()) / 1000;
        if (rem <= 0) break;
        br_wait_ms(&b->sync, (int)(rem > 50 ? 50 : rem));
    }

    char *resp = (b->rpc_done && b->rpc_ok) ? b->rpc_resp_json : NULL;
    if (resp) b->rpc_resp_json = NULL;
    else {
        free(b->rpc_resp_json);
        b->rpc_resp_json = NULL;
    }
    b->rpc_busy    = false;
    b->rpc_pending = false;
    b->rpc_done    = false;
    br_broadcast(&b->sync);
    br_unlock(&b->sync);
    return resp;
}

bool rosie_cu_bridge_observe(RosieCuBridge *b, RosieSceneGraph *scene_io, int timeout_ms) {
    if (!b || !scene_io) return false;
    char *resp = bridge_rpc_call(b, "\"op\":\"observe\"", timeout_ms);
    if (!resp) {
        fprintf(stderr, "rosie-bridge: observe RPC timeout/no-resp\n");
        fflush(stderr);
        return false;
    }
    bool ok = rosie_cu_bridge_parse_observe_json(resp, scene_io);
    if (!ok) {
        fprintf(stderr, "rosie-bridge: observe returned error: %.200s\n", resp);
        fflush(stderr);
    }
    free(resp);
    return ok;
}

bool rosie_cu_bridge_click(RosieCuBridge *b, uint32_t bridge_elem_id, const char *label_hint, int timeout_ms) {
    if (!b) return false;
    RosieStr body;
    rosie_str_init(&body, 128);
    rosie_str_append_fmt(&body, "\"op\":\"click\",\"elem\":%u,\"label\":\"", bridge_elem_id);
    if (label_hint && *label_hint) rosie_json_append_escaped(&body, label_hint);
    rosie_str_append_char(&body, '"');

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_type(RosieCuBridge *b, uint32_t bridge_elem_id, const char *text,
                          bool submit, int timeout_ms) {
    if (!b || !text) return false;
    RosieStr body;
    rosie_str_init(&body, strlen(text) + 96u);
    rosie_str_append_fmt(&body, "\"op\":\"type\",\"elem\":%u,\"submit\":%s,\"text\":\"",
                         bridge_elem_id, submit ? "true" : "false");
    rosie_json_append_escaped(&body, text);
    rosie_str_append_char(&body, '"');

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_scroll(RosieCuBridge *b, int32_t dy, int timeout_ms) {
    if (!b) return false;
    char body[64];
    snprintf(body, sizeof(body), "\"op\":\"scroll\",\"dy\":%d", dy);
    char *resp = bridge_rpc_call(b, body, timeout_ms);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_navigate(RosieCuBridge *b, const char *url, int timeout_ms) {
    if (!b || !url || !*url) return false;
    RosieStr body;
    rosie_str_init(&body, strlen(url) + 64u);
    rosie_str_append(&body, "\"op\":\"navigate\",\"url\":\"");
    rosie_json_append_escaped(&body, url);
    rosie_str_append_char(&body, '"');

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_read_text(RosieCuBridge *b, char *out, size_t out_cap, int timeout_ms) {
    if (!b || !out || out_cap == 0u) return false;
    out[0] = '\0';
    char *resp = bridge_rpc_call(b, "\"op\":\"read\"", timeout_ms);
    if (!resp) return false;
    bool ok = false;
    bool got = json_get_bool(resp, "ok", &ok) && ok && json_get_str(resp, "text", out, out_cap);
    free(resp);
    return got && out[0] != '\0';
}

bool rosie_cu_bridge_back(RosieCuBridge *b, int timeout_ms) {
    if (!b) return false;
    char *resp = bridge_rpc_call(b, "\"op\":\"back\"", timeout_ms);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_switch_tab(RosieCuBridge *b, const char *query, int timeout_ms) {
    if (!b || !query || !*query) return false;
    RosieStr body;
    rosie_str_init(&body, strlen(query) + 64u);
    rosie_str_append(&body, "\"op\":\"switch_tab\",\"query\":\"");
    rosie_json_append_escaped(&body, query);
    rosie_str_append_char(&body, '"');
    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_new_tab(RosieCuBridge *b, const char *url, int timeout_ms) {
    if (!b) return false;
    RosieStr body;
    rosie_str_init(&body, (url ? strlen(url) : 0u) + 64u);
    rosie_str_append(&body, "\"op\":\"new_tab\",\"url\":\"");
    if (url && *url) rosie_json_append_escaped(&body, url);
    rosie_str_append_char(&body, '"');
    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_close_tab(RosieCuBridge *b, const char *query, int timeout_ms) {
    if (!b) return false;
    RosieStr body;
    rosie_str_init(&body, (query ? strlen(query) : 0u) + 64u);
    rosie_str_append(&body, "\"op\":\"close_tab\",\"query\":\"");
    if (query && *query) rosie_json_append_escaped(&body, query);
    rosie_str_append_char(&body, '"');
    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_wait_text(RosieCuBridge *b, const char *needle, int timeout_ms) {
    if (!b) return false;
    int wait_ms = (timeout_ms > 0) ? timeout_ms : 3000;
    if (wait_ms > 15000) wait_ms = 15000;

    RosieStr body;
    rosie_str_init(&body, (needle ? strlen(needle) : 0u) + 96u);
    rosie_str_append_fmt(&body, "\"op\":\"wait\",\"timeout_ms\":%d,\"text\":\"", wait_ms);
    if (needle && *needle) rosie_json_append_escaped(&body, needle);
    rosie_str_append_char(&body, '"');

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", wait_ms + 600);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_fill_form(RosieCuBridge *b,
                               const RosieBridgeFormField *fields, size_t n_fields,
                               uint32_t submit_elem_id, const char *submit_label,
                               int timeout_ms) {
    if (!b || !fields || n_fields == 0u) return false;
    RosieStr body;
    rosie_str_init(&body, 256u + n_fields * 96u);
    rosie_str_append(&body, "\"op\":\"fill_form\",\"fields\":[");
    for (size_t i = 0u; i < n_fields; i++) {
        if (i > 0u) rosie_str_append_char(&body, ',');
        rosie_str_append_fmt(&body, "{\"elem\":%u,\"label\":\"", fields[i].elem_id);
        if (fields[i].label && *fields[i].label) rosie_json_append_escaped(&body, fields[i].label);
        rosie_str_append(&body, "\",\"text\":\"");
        if (fields[i].text && *fields[i].text) rosie_json_append_escaped(&body, fields[i].text);
        rosie_str_append(&body, "\"}");
    }
    rosie_str_append_fmt(&body, "],\"submit_elem\":%u,\"submit_label\":\"", submit_elem_id);
    if (submit_label && *submit_label) rosie_json_append_escaped(&body, submit_label);
    rosie_str_append_char(&body, '"');

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms > 0 ? timeout_ms : 1500);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

/* ---------- Protocol v3: Silent Background Browser Lane & Semantic Anchor Picker ---------- */

static void append_anchor_json(RosieStr *body, const RosieSemanticAnchor *a) {
    rosie_str_append(body, "{\"role\":\"");
    if (a && a->role[0]) rosie_json_append_escaped(body, a->role);
    rosie_str_append(body, "\",\"aria_label\":\"");
    if (a && a->aria_label[0]) rosie_json_append_escaped(body, a->aria_label);
    rosie_str_append(body, "\",\"test_id\":\"");
    if (a && a->test_id[0]) rosie_json_append_escaped(body, a->test_id);
    rosie_str_append(body, "\",\"text_hint\":\"");
    if (a && a->text_hint[0]) rosie_json_append_escaped(body, a->text_hint);
    rosie_str_append(body, "\",\"landmark\":\"");
    if (a && a->landmark[0]) rosie_json_append_escaped(body, a->landmark);
    rosie_str_append(body, "\",\"near_text\":\"");
    if (a && a->near_text[0]) rosie_json_append_escaped(body, a->near_text);
    rosie_str_append_fmt(body, "\",\"contenteditable\":%s,\"nth\":%d}",
                         (a && a->contenteditable) ? "true" : "false",
                         a ? (int)a->nth : 0);
}

bool rosie_cu_bridge_parse_anchor_json(const char *json, RosieSemanticAnchor *out) {
    if (!json || !*json || !out) return false;
    memset(out, 0, sizeof(*out));
    const char *scope = json;
    const char *sub = strstr(json, "\"anchor\"");
    if (sub) {
        const char *brace = strchr(sub, '{');
        if (brace) scope = brace;
    }
    (void)json_get_str(scope, "role", out->role, sizeof(out->role));
    (void)json_get_str(scope, "aria_label", out->aria_label, sizeof(out->aria_label));
    (void)json_get_str(scope, "test_id", out->test_id, sizeof(out->test_id));
    (void)json_get_str(scope, "text_hint", out->text_hint, sizeof(out->text_hint));
    (void)json_get_str(scope, "landmark", out->landmark, sizeof(out->landmark));
    (void)json_get_str(scope, "near_text", out->near_text, sizeof(out->near_text));
    (void)json_get_str(scope, "fallback_intent", out->fallback_intent, sizeof(out->fallback_intent));
    (void)json_get_bool(scope, "contenteditable", &out->contenteditable);
    int64_t nth = 0;
    if (json_get_int(scope, "nth", &nth)) out->nth = (int32_t)nth;
    return rosie_wf_semantic_anchor_valid(out);
}

bool rosie_cu_bridge_bg_tab(RosieCuBridge *b, const char *url, bool reuse,
                            int32_t *tab_id_out, int timeout_ms) {
    if (!b || !url || !*url || !tab_id_out) return false;
    *tab_id_out = 0;
    RosieStr body;
    rosie_str_init(&body, strlen(url) + 96u);
    rosie_str_append(&body, "\"op\":\"bg_tab\",\"url\":\"");
    rosie_json_append_escaped(&body, url);
    rosie_str_append_fmt(&body, "\",\"reuse\":%s", reuse ? "true" : "false");

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms > 0 ? timeout_ms : 8000);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    int64_t tid = 0;
    bool got = json_get_bool(resp, "ok", &ok) && ok && json_get_int(resp, "tab_id", &tid) && tid > 0;
    free(resp);
    if (got) *tab_id_out = (int32_t)tid;
    return got;
}

bool rosie_cu_bridge_observe_tab(RosieCuBridge *b, int32_t tab_id,
                                 RosieSceneGraph *scene_io, int timeout_ms) {
    if (!b || !scene_io) return false;
    char req[96];
    if (tab_id > 0) snprintf(req, sizeof(req), "\"op\":\"observe\",\"tab_id\":%d", (int)tab_id);
    else            rosie_strlcpy(req, "\"op\":\"observe\"", sizeof(req));
    char *resp = bridge_rpc_call(b, req, timeout_ms > 0 ? timeout_ms : 1200);
    if (!resp) return false;
    bool ok = rosie_cu_bridge_parse_observe_json(resp, scene_io);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_anchor_click(RosieCuBridge *b, int32_t tab_id,
                                  const RosieSemanticAnchor *anchor, int timeout_ms) {
    if (!b || !anchor) return false;
    RosieStr body;
    rosie_str_init(&body, 512u);
    rosie_str_append_fmt(&body, "\"op\":\"anchor_click\",\"tab_id\":%d,\"anchor\":", (int)tab_id);
    append_anchor_json(&body, anchor);

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms > 0 ? timeout_ms : 2000);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_anchor_type(RosieCuBridge *b, int32_t tab_id,
                                 const RosieSemanticAnchor *anchor,
                                 const char *text, bool submit, int timeout_ms) {
    if (!b || !text) return false;
    RosieStr body;
    rosie_str_init(&body, 512u + strlen(text) * 2u);
    rosie_str_append_fmt(&body, "\"op\":\"anchor_type\",\"tab_id\":%d,\"submit\":%s,\"text\":\"",
                         (int)tab_id, submit ? "true" : "false");
    rosie_json_append_escaped(&body, text);
    rosie_str_append(&body, "\",\"anchor\":");
    append_anchor_json(&body, anchor);

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms > 0 ? timeout_ms : 2500);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_anchor_key(RosieCuBridge *b, int32_t tab_id,
                                const RosieSemanticAnchor *anchor_opt,
                                const char *key, int timeout_ms) {
    if (!b || !key || !*key) return false;
    RosieStr body;
    rosie_str_init(&body, 512u);
    rosie_str_append_fmt(&body, "\"op\":\"anchor_key\",\"tab_id\":%d,\"key\":\"", (int)tab_id);
    rosie_json_append_escaped(&body, key);
    rosie_str_append(&body, "\"");
    if (anchor_opt && rosie_wf_semantic_anchor_valid(anchor_opt)) {
        rosie_str_append(&body, ",\"anchor\":");
        append_anchor_json(&body, anchor_opt);
    }

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms > 0 ? timeout_ms : 2000);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_anchor_extract(RosieCuBridge *b, int32_t tab_id,
                                    const RosieSemanticAnchor *anchor_opt,
                                    char *out, size_t out_cap, int timeout_ms) {
    if (!b || !out || out_cap == 0u) return false;
    out[0] = '\0';
    RosieStr body;
    rosie_str_init(&body, 512u);
    rosie_str_append_fmt(&body, "\"op\":\"anchor_extract\",\"tab_id\":%d", (int)tab_id);
    if (anchor_opt && rosie_wf_semantic_anchor_valid(anchor_opt)) {
        rosie_str_append(&body, ",\"anchor\":");
        append_anchor_json(&body, anchor_opt);
    }

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms > 0 ? timeout_ms : 2500);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    bool got = json_get_bool(resp, "ok", &ok) && ok && json_get_str(resp, "text", out, out_cap);
    free(resp);
    return got && out[0] != '\0';
}

bool rosie_cu_bridge_scroll_tab(RosieCuBridge *b, int32_t tab_id, int32_t dy, int timeout_ms) {
    if (!b) return false;
    char req[96];
    snprintf(req, sizeof(req), "\"op\":\"scroll\",\"tab_id\":%d,\"dy\":%d", (int)tab_id, (int)dy);
    char *resp = bridge_rpc_call(b, req, timeout_ms > 0 ? timeout_ms : 1200);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_navigate_tab(RosieCuBridge *b, int32_t tab_id, const char *url, int timeout_ms) {
    if (!b || !url || !*url) return false;
    RosieStr body;
    rosie_str_init(&body, strlen(url) + 96u);
    rosie_str_append_fmt(&body, "\"op\":\"navigate\",\"tab_id\":%d,\"url\":\"", (int)tab_id);
    rosie_json_append_escaped(&body, url);
    rosie_str_append_char(&body, '"');
    char *resp = bridge_rpc_call(b, body.data ? body.data : "", timeout_ms > 0 ? timeout_ms : 8000);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_close_tab_id(RosieCuBridge *b, int32_t tab_id, int timeout_ms) {
    if (!b || tab_id <= 0) return false;
    char req[64];
    snprintf(req, sizeof(req), "\"op\":\"close_tab\",\"tab_id\":%d", (int)tab_id);
    char *resp = bridge_rpc_call(b, req, timeout_ms > 0 ? timeout_ms : 2000);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_wait_calm(RosieCuBridge *b, int32_t tab_id,
                               const char *needle_opt, int quiet_ms, int timeout_ms) {
    if (!b) return false;
    int w_ms = (timeout_ms > 0) ? timeout_ms : 10000;
    if (w_ms > 60000) w_ms = 60000;
    int q_ms = (quiet_ms >= 150) ? quiet_ms : 1200;

    RosieStr body;
    rosie_str_init(&body, (needle_opt ? strlen(needle_opt) : 0u) + 128u);
    rosie_str_append_fmt(&body, "\"op\":\"wait_calm\",\"tab_id\":%d,\"quiet_ms\":%d,\"timeout_ms\":%d,\"text\":\"",
                         (int)tab_id, q_ms, w_ms);
    if (needle_opt && *needle_opt) rosie_json_append_escaped(&body, needle_opt);
    rosie_str_append_char(&body, '"');

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", w_ms + 1000);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    (void)json_get_bool(resp, "ok", &ok);
    free(resp);
    return ok;
}

bool rosie_cu_bridge_pick_element(RosieCuBridge *b, const char *prompt,
                                  RosieSemanticAnchor *anchor_out,
                                  char *page_url_out, size_t url_cap,
                                  int timeout_ms) {
    if (!b || !anchor_out) return false;
    memset(anchor_out, 0, sizeof(*anchor_out));
    if (page_url_out && url_cap > 0u) page_url_out[0] = '\0';

    int w_ms = (timeout_ms > 0) ? timeout_ms : 30000;
    RosieStr body;
    rosie_str_init(&body, (prompt ? strlen(prompt) : 0u) + 128u);
    rosie_str_append_fmt(&body, "\"op\":\"pick_element\",\"timeout_ms\":%d,\"prompt\":\"", w_ms);
    if (prompt && *prompt) rosie_json_append_escaped(&body, prompt);
    rosie_str_append_char(&body, '"');

    char *resp = bridge_rpc_call(b, body.data ? body.data : "", w_ms + 1000);
    rosie_str_clear(&body);
    if (!resp) return false;
    bool ok = false;
    bool got = json_get_bool(resp, "ok", &ok) && ok &&
               rosie_cu_bridge_parse_anchor_json(resp, anchor_out);
    if (got && page_url_out && url_cap > 0u) {
        (void)json_get_str(resp, "url", page_url_out, url_cap);
    }
    free(resp);
    return got;
}

/* ---------- Native Messaging Stdio <-> Localhost WS Proxy (Firefox 162+ & Chromium) ---------- */

static void br_sleep_ms(int ms) {
    if (ms <= 0) return;
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
#endif
}

static bool br_ws_send_masked_text(RosieSocket fd, const uint8_t *payload, size_t len) {
    size_t need = len + 20u;
    uint8_t stack_buf[1536];
    uint8_t *buf = (need <= sizeof(stack_buf)) ? stack_buf : (uint8_t *)malloc(need);
    if (!buf) return false;
    size_t flen = rosie_ws_encode_frame(buf, need, ROSIE_WS_OP_TEXT, true, payload, len);
    bool ok = (flen > 0u) && br_sock_send_all(fd, buf, flen, 1500);
    if (buf != stack_buf) free(buf);
    return ok;
}

static bool nm_write_msg(const uint8_t *data, size_t len) {
    if (!data || len == 0u || len > 1024u * 1024u) return false;
    uint8_t hdr[4] = {
        (uint8_t)(len & 0xFFu),
        (uint8_t)((len >> 8) & 0xFFu),
        (uint8_t)((len >> 16) & 0xFFu),
        (uint8_t)((len >> 24) & 0xFFu),
    };
    if (fwrite(hdr, 1u, 4u, stdout) != 4u) return false;
    if (fwrite(data, 1u, len, stdout) != len) return false;
    return fflush(stdout) == 0;
}

typedef struct {
    BrSync      sync;
    RosieSocket ws_fd;
    bool        ws_ready;
    bool        eof;
} NmProxyState;

static void nm_stdin_loop(NmProxyState *st) {
    for (;;) {
        uint8_t hdr[4];
        if (fread(hdr, 1u, 4u, stdin) != 4u) break;
        uint32_t mlen = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) |
                        ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
        if (mlen == 0u || mlen > 1024u * 1024u) break;
        uint8_t *buf = (uint8_t *)malloc(mlen + 1u);
        if (!buf) break;
        if (fread(buf, 1u, mlen, stdin) != mlen) {
            free(buf);
            break;
        }
        buf[mlen] = '\0';

        br_lock(&st->sync);
        if (st->ws_ready && st->ws_fd != ROSIE_INVALID_SOCKET) {
            if (!br_ws_send_masked_text(st->ws_fd, buf, mlen)) {
                st->ws_ready = false;
            }
        }
        br_unlock(&st->sync);
        free(buf);
    }
    br_lock(&st->sync);
    st->eof = true;
    br_broadcast(&st->sync);
    br_unlock(&st->sync);
}

#ifdef _WIN32
static DWORD WINAPI nm_stdin_thread(LPVOID p) {
    nm_stdin_loop((NmProxyState *)p);
    return 0;
}
#else
static void *nm_stdin_thread(void *p) {
    nm_stdin_loop((NmProxyState *)p);
    return NULL;
}
#endif

static RosieSocket nm_connect_ws(uint16_t port) {
    RosieSocket fd = rosie_sock_connect("127.0.0.1", (int)port, 1500);
    if (fd == ROSIE_INVALID_SOCKET) return ROSIE_INVALID_SOCKET;

    static const char k_req[] =
        "GET /bridge HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: cm9zaWUtbmF0aXZlLWJyaWRnZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    if (!br_sock_send_all(fd, (const uint8_t *)k_req, sizeof(k_req) - 1u, 1500)) {
        rosie_sock_close(fd);
        return ROSIE_INVALID_SOCKET;
    }

    char resp[512];
    size_t rlen = 0u;
    int64_t deadline = rosie_time_monotonic_us() + 1500000;
    bool upgraded = false;
    while (rlen + 1u < sizeof(resp)) {
        int64_t rem = (deadline - rosie_time_monotonic_us()) / 1000;
        if (rem <= 0 || !rosie_sock_wait_io(fd, true, false, (int)rem)) break;
        int rc = br_sock_recv(fd, (uint8_t *)(resp + rlen), sizeof(resp) - 1u - rlen);
        if (rc <= 0) break;
        rlen += (size_t)rc;
        resp[rlen] = '\0';
        if (strstr(resp, "\r\n\r\n") != NULL) {
            upgraded = (strstr(resp, " 101 ") != NULL);
            break;
        }
    }
    if (!upgraded) {
        rosie_sock_close(fd);
        return ROSIE_INVALID_SOCKET;
    }
    rosie_sock_set_nonblocking(fd, true);
    return fd;
}

int rosie_cu_bridge_run_stdio_proxy(uint16_t port) {
    if (port == 0u) port = ROSIE_CU_BRIDGE_DEFAULT_PORT;
    if (!rosie_net_init()) return 1;
#ifdef _WIN32
    (void)_setmode(_fileno(stdin), _O_BINARY);
    (void)_setmode(_fileno(stdout), _O_BINARY);
#endif

    NmProxyState st;
    memset(&st, 0, sizeof(st));
    st.ws_fd = ROSIE_INVALID_SOCKET;
    br_sync_init(&st.sync);

#ifdef _WIN32
    st.sync.th = CreateThread(NULL, 0, nm_stdin_thread, &st, 0, NULL);
    st.sync.th_alive = (st.sync.th != NULL);
#else
    st.sync.th_alive = (pthread_create(&st.sync.th, NULL, nm_stdin_thread, &st) == 0);
#endif
    if (!st.sync.th_alive) {
        br_sync_destroy(&st.sync);
        return 1;
    }

    for (;;) {
        br_lock(&st.sync);
        bool done = st.eof;
        br_unlock(&st.sync);
        if (done) break;

        RosieSocket fd = nm_connect_ws(port);
        if (fd == ROSIE_INVALID_SOCKET) {
            br_sleep_ms(600);
            continue;
        }

        br_lock(&st.sync);
        st.ws_fd    = fd;
        st.ws_ready = true;
        br_unlock(&st.sync);

        static const char k_hello[] = "{\"event\":\"hello\",\"client\":\"rosie-native-bridge\"}";
        (void)br_ws_send_masked_text(fd, (const uint8_t *)k_hello, sizeof(k_hello) - 1u);

        RosieWsReader reader;
        rosie_ws_reader_init(&reader, false);
        reader.allow_text = true;

        bool alive = true;
        while (alive) {
            br_lock(&st.sync);
            bool stop = st.eof || !st.ws_ready;
            br_unlock(&st.sync);
            if (stop) break;

            if (!rosie_sock_wait_io(fd, true, false, 100)) continue;
            uint8_t tmp[4096];
            int rc = br_sock_recv(fd, tmp, sizeof(tmp));
            if (rc == -2) continue;
            if (rc <= 0) break;
            if (!rosie_ws_reader_push(&reader, tmp, (size_t)rc)) break;

            for (;;) {
                RosieWsEvent ev = rosie_ws_reader_next(&reader);
                if (ev == ROSIE_WS_MSG_NONE) break;
                if (ev == ROSIE_WS_MSG_TEXT || ev == ROSIE_WS_MSG_BINARY) {
                    if (!nm_write_msg(reader.msg_buf, reader.msg_len)) {
                        alive = false;
                        break;
                    }
                } else if (ev == ROSIE_WS_MSG_PING) {
                    uint8_t pong[140];
                    size_t plen = rosie_ws_encode_frame(pong, sizeof(pong), ROSIE_WS_OP_PONG, true,
                                                        reader.ctrl_buf, reader.ctrl_len);
                    if (plen > 0u) (void)br_sock_send_all(fd, pong, plen, 1000);
                } else if (ev != ROSIE_WS_MSG_PONG) {
                    alive = false;
                    break;
                }
            }
        }

        rosie_ws_reader_clear(&reader);
        br_lock(&st.sync);
        st.ws_ready = false;
        st.ws_fd    = ROSIE_INVALID_SOCKET;
        br_unlock(&st.sync);
        rosie_sock_close(fd);
    }

#ifdef _WIN32
    WaitForSingleObject(st.sync.th, 1000);
    CloseHandle(st.sync.th);
#else
    pthread_join(st.sync.th, NULL);
#endif
    br_sync_destroy(&st.sync);
    return 0;
}
