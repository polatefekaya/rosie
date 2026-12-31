/* Pure C17 Portable Rosie Assistant Runtime (`src/core/rosie_runtime.c`). */
#ifndef _WIN32
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif

#include "core/rosie_runtime.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* ---------- 1. Portable On-Demand Dual Smart Home Transport (MQTT + Home Assistant) ---------- */

static bool rt_iot_is_safe_ident(const char *s) {
    if (!s || !*s) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.')) {
            return false;
        }
    }
    return true;
}

#ifdef _WIN32
static bool rt_sock_send_all(SOCKET fd, const uint8_t *buf, size_t len) {
    size_t off = 0u;
    while (off < len) {
        int nw = send(fd, (const char *)(buf + off), (int)(len - off), 0);
        if (nw > 0) off += (size_t)nw;
        else return false;
    }
    return true;
}
#else
static bool rt_sock_send_all(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0u;
    while (off < len) {
        ssize_t nw = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (nw > 0) off += (size_t)nw;
        else if (nw < 0 && errno == EINTR) continue;
        else return false;
    }
    return true;
}
#endif

static bool rt_iot_mqtt_publish(void *ctx, const char *topic, const char *payload, bool retain) {
    RosieRuntimeIot *iot = (RosieRuntimeIot *)ctx;
    if (!iot || !iot->configured || !iot->mqtt_enabled || !iot->mqtt_host[0] || !topic || !*topic) {
        return false;
    }
    int port = (iot->mqtt_port > 0 && iot->mqtt_port <= 65535) ? iot->mqtt_port : 1883;
    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%d", port);

#ifdef _WIN32
    WSADATA wsa;
    bool wsa_ok = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    if (!wsa_ok) return false;
#endif

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(iot->mqtt_host, port_s, &hints, &res) != 0 || !res) {
#ifdef _WIN32
        WSACleanup();
#endif
        return false;
    }

#ifdef _WIN32
    SOCKET fd = INVALID_SOCKET;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd == INVALID_SOCKET) continue;
        DWORD tv = 2000u;
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
        if (connect(fd, ai->ai_addr, (int)ai->ai_addrlen) == 0) break;
        closesocket(fd);
        fd = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    if (fd == INVALID_SOCKET) { WSACleanup(); return false; }
#else
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) return false;
#endif

    uint8_t pkt[1024];
    bool ok = false;
    size_t clen = rosie_mqtt_encode_connect(
        "rosie-runtime",
        iot->mqtt_user[0] ? iot->mqtt_user : NULL,
        iot->mqtt_pass[0] ? iot->mqtt_pass : NULL,
        15u, pkt, sizeof(pkt));
    if (clen > 0u && rt_sock_send_all(fd, pkt, clen)) {
        uint8_t rx[16];
#ifdef _WIN32
        int nr = recv(fd, (char *)rx, (int)sizeof(rx), 0);
#else
        ssize_t nr = recv(fd, rx, sizeof(rx), 0);
#endif
        RosieMqttPacket ack;
        if (nr > 0 && rosie_mqtt_decode(rx, (size_t)nr, &ack) == 1 &&
            ack.packet_type == ROSIE_MQTT_CONNACK && ack.connack_rc == 0u) {
            const uint8_t *pl = (const uint8_t *)(payload ? payload : "");
            size_t plen = rosie_mqtt_encode_publish(topic, pl, strlen((const char *)pl),
                                                    retain, pkt, sizeof(pkt));
            if (plen > 0u && rt_sock_send_all(fd, pkt, plen)) ok = true;
            size_t dlen = rosie_mqtt_encode_disconnect(pkt, sizeof(pkt));
            if (dlen > 0u) (void)rt_sock_send_all(fd, pkt, dlen);
        }
    }

#ifdef _WIN32
    closesocket(fd);
    WSACleanup();
#else
    close(fd);
#endif
    return ok;
}

/* Portable zero-argv-secret curl invocation (passes Bearer header + body cleanly via stdin `--config -`). */
static bool rt_curl_post_stdin(const char *url, const char *token, const char *body_json) {
    if (!url || !*url) return false;
    RosieStr cfg;
    rosie_str_init(&cfg, 512u);
    rosie_str_append(&cfg, "url = \"");
    for (const char *p = url; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20u || c == 0x7fu) continue;
        if (c == '"' || c == '\\') rosie_str_append_char(&cfg, '\\');
        rosie_str_append_char(&cfg, (char)c);
    }
    rosie_str_append(&cfg, "\"\nheader = \"Content-Type: application/json\"\n");
    if (token && *token) {
        rosie_str_append(&cfg, "header = \"Authorization: Bearer ");
        for (const char *p = token; *p; p++) {
            unsigned char c = (unsigned char)*p;
            if (c < 0x20u || c == 0x7fu) continue;
            if (c == '"' || c == '\\') rosie_str_append_char(&cfg, '\\');
            rosie_str_append_char(&cfg, (char)c);
        }
        rosie_str_append(&cfg, "\"\n");
    }
    rosie_str_append(&cfg, "data-raw = \"");
    const char *b = (body_json && *body_json) ? body_json : "{}";
    for (const char *p = b; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20u || c == 0x7fu) continue;
        if (c == '"' || c == '\\') rosie_str_append_char(&cfg, '\\');
        rosie_str_append_char(&cfg, (char)c);
    }
    rosie_str_append(&cfg, "\"\n");
    if (!cfg.data) { rosie_str_clear(&cfg); return false; }

    bool ok = false;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa = { (DWORD)sizeof(sa), NULL, TRUE };
    HANDLE in_r = NULL, in_w = NULL;
    if (CreatePipe(&in_r, &in_w, &sa, 0u)) {
        SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0u);
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        memset(&pi, 0, sizeof(pi));
        si.cb         = (DWORD)sizeof(si);
        si.dwFlags    = STARTF_USESTDHANDLES;
        si.hStdInput  = in_r;
        si.hStdOutput = INVALID_HANDLE_VALUE;
        si.hStdError  = INVALID_HANDLE_VALUE;
        char cmd[] = "curl.exe -sS -f --max-time 5 --config -";
        if (CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            CloseHandle(in_r); in_r = NULL;
            DWORD nw = 0u;
            (void)WriteFile(in_w, cfg.data, (DWORD)cfg.len, &nw, NULL);
            CloseHandle(in_w); in_w = NULL;
            if (WaitForSingleObject(pi.hProcess, 6000u) == WAIT_OBJECT_0) {
                DWORD ec = 1u;
                if (GetExitCodeProcess(pi.hProcess, &ec) && ec == 0u) ok = true;
            } else {
                TerminateProcess(pi.hProcess, 1u);
            }
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        if (in_r) CloseHandle(in_r);
        if (in_w) CloseHandle(in_w);
    }
#else
    int in_p[2] = { -1, -1 };
    if (pipe2(in_p, O_CLOEXEC) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            (void)dup2(in_p[0], STDIN_FILENO);
            int dn = open("/dev/null", O_WRONLY | O_CLOEXEC);
            if (dn >= 0) {
                (void)dup2(dn, STDOUT_FILENO);
                (void)dup2(dn, STDERR_FILENO);
                close(dn);
            }
            close(in_p[0]); close(in_p[1]);
            const char *argv[] = { "curl", "-sS", "-f", "--max-time", "5", "--config", "-", NULL };
            execvp("curl", (char *const *)argv);
            _exit(127);
        } else if (pid > 0) {
            close(in_p[0]);
            size_t off = 0u;
            while (off < cfg.len) {
                ssize_t nw = write(in_p[1], cfg.data + off, cfg.len - off);
                if (nw > 0) off += (size_t)nw;
                else if (nw < 0 && errno == EINTR) continue;
                else break;
            }
            close(in_p[1]);
            int st = 0;
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
            ok = (WIFEXITED(st) && WEXITSTATUS(st) == 0);
        } else {
            close(in_p[0]); close(in_p[1]);
        }
    }
#endif

    rosie_secure_zero(cfg.data, cfg.len);
    rosie_str_clear(&cfg);
    return ok;
}

static bool rt_iot_ha_call_service(void *ctx,
                                   const char *domain,
                                   const char *service,
                                   const char *entity_id,
                                   const char *data_json) {
    RosieRuntimeIot *iot = (RosieRuntimeIot *)ctx;
    if (!iot || !iot->configured || !iot->ha_enabled || !iot->ha_url[0]) return false;
    if (!rosie_str_starts_with(iot->ha_url, "http://") &&
        !rosie_str_starts_with(iot->ha_url, "https://")) {
        return false;
    }
    if (!rt_iot_is_safe_ident(domain) || !rt_iot_is_safe_ident(service)) return false;
    if (entity_id && *entity_id && !rt_iot_is_safe_ident(entity_id)) return false;

    size_t ulen = strlen(iot->ha_url);
    while (ulen > 0u && iot->ha_url[ulen - 1u] == '/') ulen--;
    char endpoint[384];
    snprintf(endpoint, sizeof(endpoint), "%.*s/api/services/%s/%s",
             (int)ulen, iot->ha_url, domain, service);

    RosieStr body;
    rosie_str_init(&body, 256u);
    if (data_json && data_json[0] == '{') {
        rosie_str_append(&body, data_json);
    } else {
        rosie_str_append(&body, "{");
        if (entity_id && *entity_id) {
            rosie_str_append(&body, "\"entity_id\":\"");
            rosie_json_append_escaped(&body, entity_id);
            rosie_str_append(&body, "\"");
        }
        rosie_str_append(&body, "}");
    }
    bool ok = rt_curl_post_stdin(endpoint, iot->ha_token, body.data ? body.data : "{}");
    rosie_str_clear(&body);
    return ok;
}

static void rt_iot_clear(RosieRuntimeIot *iot) {
    if (!iot) return;
    rosie_secure_zero(iot->mqtt_pass, sizeof(iot->mqtt_pass));
    rosie_secure_zero(iot->ha_token, sizeof(iot->ha_token));
    memset(iot, 0, sizeof(*iot));
}

static void rt_reload_iot_locked(RosieRuntime *rt) {
    if (!rt || !rt->iot_cfg_path[0]) return;
    int64_t mt = rosie_fs_mtime_us(rt->iot_cfg_path);
    if (rt->iot_rt.cfg_path[0] &&
        strcmp(rt->iot_rt.cfg_path, rt->iot_cfg_path) == 0 &&
        rt->iot_rt.cfg_mtime_us == mt) {
        return;
    }
    rt_iot_clear(&rt->iot_rt);
    rosie_strlcpy(rt->iot_rt.cfg_path, rt->iot_cfg_path, sizeof(rt->iot_rt.cfg_path));
    rt->iot_rt.cfg_mtime_us = mt;
    rosie_iot_init(&rt->iot_hub, NULL, NULL);
    if (mt <= 0) return;

    RosieIotConfig cfg;
    if (!rosie_iot_config_load(rt->iot_cfg_path, &cfg)) {
        rosie_iot_config_clear(&cfg);
        return;
    }
    rosie_iot_config_sync_flags(&cfg);
    bool use_mqtt = cfg.mqtt_enabled && cfg.mqtt_host[0] != '\0';
    bool use_ha   = cfg.ha_enabled && cfg.ha_url[0] != '\0';
    if (!use_mqtt && !use_ha && !rt->host.iot_transport) {
        rosie_iot_config_clear(&cfg);
        return;
    }

    rt->iot_rt.mqtt_enabled = use_mqtt;
    rt->iot_rt.ha_enabled   = use_ha;
    rosie_strlcpy(rt->iot_rt.mqtt_host, cfg.mqtt_host, sizeof(rt->iot_rt.mqtt_host));
    rt->iot_rt.mqtt_port = (cfg.mqtt_port > 0) ? (int)cfg.mqtt_port : 1883;
    rosie_strlcpy(rt->iot_rt.mqtt_user, cfg.mqtt_user, sizeof(rt->iot_rt.mqtt_user));
    rosie_strlcpy(rt->iot_rt.mqtt_pass, cfg.mqtt_pass, sizeof(rt->iot_rt.mqtt_pass));
    rosie_strlcpy(rt->iot_rt.ha_url,    cfg.ha_url,    sizeof(rt->iot_rt.ha_url));
    rosie_strlcpy(rt->iot_rt.ha_token,  cfg.ha_token,  sizeof(rt->iot_rt.ha_token));
    rt->iot_rt.configured = true;

    const RosieIotTransport *tr = rt->host.iot_transport;
    void *tr_ctx = rt->host.iot_transport_ctx;
    if (!tr) {
        rt->iot_rt.transport.name            = "rosie-portable-iot";
        rt->iot_rt.transport.ctx             = &rt->iot_rt;
        rt->iot_rt.transport.mqtt_publish    = use_mqtt ? rt_iot_mqtt_publish : NULL;
        rt->iot_rt.transport.ha_call_service = use_ha ? rt_iot_ha_call_service : NULL;
        tr     = &rt->iot_rt.transport;
        tr_ctx = &rt->iot_rt;
    }
    rosie_iot_init(&rt->iot_hub, tr, tr_ctx);
    (void)rosie_iot_hub_apply_config(&rt->iot_hub, &cfg);
    rosie_iot_config_clear(&cfg);
}

static void rt_reload_spk_locked(RosieRuntime *rt) {
    if (!rt || !rt->spk_vault_path[0]) return;
    int64_t mt = rosie_fs_mtime_us(rt->spk_vault_path);
    if (mt <= 0 || mt == rt->spk_vault_mtime_us) return;
    if (rosie_spk_vault_load(&rt->spk_vault, rt->spk_vault_path)) {
        rt->spk_vault_mtime_us = mt;
    }
}

/* ---------- 2. Deterministic Multilingual Personal-Fact Extractor (M76) ---------- */

static bool clean_person_name(const char *raw, char *out, size_t cap) {
    if (!raw || !out || cap < 2u) return false;
    out[0] = '\0';
    while (*raw == ' ' || *raw == '\t' || *raw == ',' || *raw == ':' || *raw == '"') raw++;
    char tmp[64];
    rosie_strlcpy(tmp, raw, sizeof(tmp));

    /* Stop at sentence boundaries or continuation clauses */
    static const char *const k_stops[] = {
        ".", "!", "?", ",", ";", "\n", "\r",
        " and ", " but ", " so ", " please", " ok", " okay",
        " ve ", " ama ", " lütfen", " tamam", " diye ", " olarak "
    };
    char *low = rosie_utf8_tolower(tmp);
    size_t cut = strlen(tmp);
    if (low) {
        for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_stops); i++) {
            const char *hit = strstr(low, k_stops[i]);
            if (hit) {
                size_t off = (size_t)(hit - low);
                if (off < cut) cut = off;
            }
        }
        free(low);
    }
    tmp[cut] = '\0';
    rosie_str_trim_inplace(tmp);

    /* Strip trailing " de" / " diyebilirsin" in Turkish ("bana Polat de") */
    size_t tlen = strlen(tmp);
    if (tlen > 3u && rosie_str_ends_with_ci(tmp, " de")) {
        tmp[tlen - 3u] = '\0';
        rosie_str_trim_inplace(tmp);
    }

    tlen = strlen(tmp);
    if (tlen < 2u || tlen > 36u) return false;

    /* Reject question words / non-names */
    static const char *const k_reject[] = {
        "what", "who", "where", "when", "why", "how", "ne", "kim", "nasıl",
        "not", "no", "yes", "nothing", "nobody", "someone", "fine", "good",
        "great", "ready", "tired", "busy", "here", "back", "sorry", "sure"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_reject); i++) {
        if (rosie_str_ieq(tmp, k_reject[i])) return false;
    }

    int words = 1;
    for (size_t i = 0u; i < tlen; i++) {
        unsigned char c = (unsigned char)tmp[i];
        if (c < 0x20u || c == 0x7fu || (c >= '0' && c <= '9')) return false;
        if (c == ' ') words++;
    }
    if (words > 3) return false;

    /* Capitalize first ASCII letter if lowercase */
    if (tmp[0] >= 'a' && tmp[0] <= 'z') tmp[0] = (char)(tmp[0] - 'a' + 'A');
    rosie_strlcpy(out, tmp, cap);
    return true;
}

bool rosie_runtime_extract_personal_fact(const char *utterance,
                                         char *key_out,
                                         size_t key_cap,
                                         char *val_out,
                                         size_t val_cap) {
    if (!utterance || !*utterance || !key_out || key_cap < 8u || !val_out || val_cap < 4u) {
        return false;
    }
    key_out[0] = '\0';
    val_out[0] = '\0';

    /* Never capture facts from questions ("What is my name?", "Benim adım ne?"). */
    if (strchr(utterance, '?') != NULL) return false;
    char *low = rosie_utf8_tolower(utterance);
    if (!low) return false;

    if (strstr(low, "what is my name") || strstr(low, "what's my name") ||
        strstr(low, "do you know my name") || strstr(low, "benim adım ne") ||
        strstr(low, "adım ne")) {
        free(low);
        return false;
    }

    static const char *const k_name_prefixes[] = {
        "my name is ",
        "my name's ",
        "call me ",
        "you can call me ",
        "benim adım ",
        "benim adim ",
        "adım ",
        "adim ",
        "bana "
    };

    bool found = false;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_name_prefixes); i++) {
        const char *pfx = k_name_prefixes[i];
        const char *hit = strstr(low, pfx);
        if (!hit) continue;
        /* For "bana <Name> de", require trailing " de" or " diyebilirsin" to avoid false hits. */
        if (strcmp(pfx, "bana ") == 0 &&
            strstr(hit + 5, " de") == NULL &&
            strstr(hit + 5, " diyebilirsin") == NULL) {
            continue;
        }
        size_t off = (size_t)(hit - low) + strlen(pfx);
        if (off >= strlen(utterance)) continue;
        char candidate[64] = "";
        if (clean_person_name(utterance + off, candidate, sizeof(candidate))) {
            rosie_strlcpy(key_out, "name", key_cap);
            rosie_strlcpy(val_out, candidate, val_cap);
            found = true;
            break;
        }
    }
    free(low);
    return found;
}

/* ---------- 3. Drop-Vault Search + 0-Hit Authorized Overview Fallback (M76) ---------- */

size_t rosie_runtime_vault_search_or_overview(const RosieAuthzCtx *authz,
                                              const uint8_t *enc_key_opt,
                                              const char *query,
                                              char *out,
                                              size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!authz || authz->incognito || !authz->data_dir[0]) return 0u;

    /* 1. Try targeted BM25 search first when query is present */
    if (query && *query) {
        RosieRagHit hits[4];
        memset(hits, 0, sizeof(hits));
        size_t n = rosie_vault_rag_search(authz, NULL, enc_key_opt, query, hits, 4u);
        if (n > 0u) {
            return rosie_vault_rag_format_prompt(hits, n, out, out_cap);
        }
    }

    /* 2. 0-hit fallback: list authorized files + safe opening previews so generic questions
     * ("what's in my vault?", "do you know my files?") ALWAYS see real vault contents! */
    RosieVaultFileInfo files[12];
    memset(files, 0, sizeof(files));
    size_t fn = rosie_vault_rag_list_files(authz, enc_key_opt, files, 12u);
    if (fn == 0u) return 0u;
    return rosie_vault_rag_format_inventory(files, fn, out, out_cap);
}

/* ---------- 4. Lifecycle & Self-State ---------- */

bool rosie_runtime_init(RosieRuntime *rt,
                        const char *data_dir_opt,
                        const char *iot_cfg_path_opt,
                        const RosieRuntimeHost *host_opt) {
    if (!rt) return false;
    memset(rt, 0, sizeof(*rt));
    rosie_mutex_init(&rt->mu);
    if (host_opt) rt->host = *host_opt;

    if (data_dir_opt && *data_dir_opt) {
        rosie_strlcpy(rt->data_dir, data_dir_opt, sizeof(rt->data_dir));
    } else {
        char *dd = rosie_user_data_dir();
        if (dd) {
            char *rd = rosie_fs_join(dd, "rosie");
            if (rd) { rosie_strlcpy(rt->data_dir, rd, sizeof(rt->data_dir)); free(rd); }
            free(dd);
        }
    }
    if (!rt->data_dir[0]) rosie_strlcpy(rt->data_dir, ".", sizeof(rt->data_dir));
    (void)rosie_fs_mkdir_p(rt->data_dir);

    {
        char *sp = rosie_fs_join(rt->data_dir, "speakers.json");
        if (sp) { rosie_strlcpy(rt->spk_vault_path, sp, sizeof(rt->spk_vault_path)); free(sp); }
        char *ap = rosie_fs_join(rt->data_dir, "audit.jsonl");
        if (ap) { rosie_strlcpy(rt->audit_path, ap, sizeof(rt->audit_path)); free(ap); }
    }
    if (iot_cfg_path_opt && *iot_cfg_path_opt) {
        rosie_strlcpy(rt->iot_cfg_path, iot_cfg_path_opt, sizeof(rt->iot_cfg_path));
    } else {
        char *ip = rosie_iot_config_default_path();
        if (ip) { rosie_strlcpy(rt->iot_cfg_path, ip, sizeof(rt->iot_cfg_path)); free(ip); }
    }

    rosie_spk_vault_init(&rt->spk_vault);
    if (rt->spk_vault_path[0] && rosie_fs_exists(rt->spk_vault_path)) {
        (void)rosie_spk_vault_load(&rt->spk_vault, rt->spk_vault_path);
        rt->spk_vault_mtime_us = rosie_fs_mtime_us(rt->spk_vault_path);
    }

    rosie_identity_init(&rt->identity, rt->data_dir, true);
    /* Seed owner name from enrolled owner profile (supports custom names like "Polat"),
     * falling back to "You" on fresh personal-desktop installs before voice enrollment. */
    const RosieSpeakerProfile *own = rosie_spk_vault_find_owner(&rt->spk_vault, NULL);
    rosie_strlcpy(rt->identity.session_owner,
                  (own && own->name[0]) ? own->name : "You",
                  sizeof(rt->identity.session_owner));
    rt->identity.session_owner_role = ROSIE_ROLE_OWNER;
    rosie_strlcpy(rt->identity.last_turn_speaker, rt->identity.session_owner,
                  sizeof(rt->identity.last_turn_speaker));
    rt->identity.last_turn_role = ROSIE_ROLE_OWNER;
    rt->identity.last_turn_ms = rosie_time_monotonic_us() / 1000LL;

    rosie_chat_init(&rt->chat);
    rt->has_enc_key = (rosie_chat_store_load_or_create_key(rt->data_dir, rt->enc_key) == 0);
    rosie_chat_store_init(&rt->chat_store, rt->data_dir, NULL, NULL);
    if (rt->has_enc_key) {
        rosie_chat_store_set_enc_key(&rt->chat_store, rt->enc_key);
    }

    {
        char *mp = rosie_fs_join(rt->data_dir, "memory.jsonl");
        rosie_usermem_init(&rt->user_mem, mp ? mp : "");
        if (mp) {
            (void)rosie_usermem_load(&rt->user_mem);
            free(mp);
        }
    }

    rosie_os_actions_init(&rt->os_actions, rt->host.os_host, rt->host.os_host_ctx);
    rosie_strlcpy(rt->os_actions.audit_path, rt->audit_path, sizeof(rt->os_actions.audit_path));
    rosie_os_ctrl_init(&rt->os_ctrl, NULL, NULL);
    rosie_strlcpy(rt->os_ctrl.audit_path, rt->audit_path, sizeof(rt->os_ctrl.audit_path));

    rt_reload_iot_locked(rt);

    rosie_action_bus_init(&rt->action_bus);
    rt->action_bus.os_actions    = &rt->os_actions;
    rt->action_bus.os_ctrl       = &rt->os_ctrl;
    rt->action_bus.chat_store    = &rt->chat_store;
    rt->action_bus.iot           = &rt->iot_hub;
    rt->action_bus.vault_enc_key = rt->has_enc_key ? rt->enc_key : NULL;
    rosie_strlcpy(rt->action_bus.audit_path, rt->audit_path, sizeof(rt->action_bus.audit_path));

    rt->auto_hush_enabled = true;
    rt->initialized = true;
    return true;
}

void rosie_runtime_clear(RosieRuntime *rt) {
    if (!rt || !rt->initialized) return;
    rosie_mutex_lock(&rt->mu);
    rosie_chat_store_clear(&rt->chat_store);
    rosie_spk_vault_clear(&rt->spk_vault);
    rt_iot_clear(&rt->iot_rt);
    rosie_secure_zero(rt->enc_key, sizeof(rt->enc_key));
    rt->initialized = false;
    rosie_mutex_unlock(&rt->mu);
    rosie_mutex_destroy(&rt->mu);
    memset(rt, 0, sizeof(*rt));
}

void rosie_runtime_reload_configs(RosieRuntime *rt) {
    if (!rt || !rt->initialized) return;
    rosie_mutex_lock(&rt->mu);
    rt_reload_spk_locked(rt);
    rt_reload_iot_locked(rt);
    rosie_mutex_unlock(&rt->mu);
}

void rosie_runtime_set_privacy(RosieRuntime *rt,
                               bool incognito,
                               bool auto_hush,
                               int idle_lock_min,
                               int quiet_start_hour,
                               int quiet_end_hour) {
    if (!rt || !rt->initialized) return;
    rosie_mutex_lock(&rt->mu);
    rosie_privacy_set_incognito(&rt->identity.privacy, incognito);
    rt->auto_hush_enabled = auto_hush;
    if (idle_lock_min > 0) {
        rt->identity.idle_lock_ms = (int64_t)idle_lock_min * 60000LL;
    } else {
        rt->identity.idle_lock_ms = 0;
    }
    rt->identity.privacy.quiet_start_hour = quiet_start_hour;
    rt->identity.privacy.quiet_end_hour   = quiet_end_hour;
    rosie_mutex_unlock(&rt->mu);
}

void rosie_runtime_panic_lock(RosieRuntime *rt) {
    if (!rt || !rt->initialized) return;
    rosie_mutex_lock(&rt->mu);
    rosie_identity_panic_lock(&rt->identity);
    rosie_chat_end(&rt->chat);
    rt->active_session_id[0]    = '\0';
    rt->active_session_owner[0] = '\0';
    rosie_mutex_unlock(&rt->mu);
}

size_t rosie_runtime_build_self_state(RosieRuntime *rt,
                                      const RosieTurnOutcome *tout,
                                      const char *cur_lang,
                                      char *out,
                                      size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!rt || !rt->initialized || !tout) return 0u;

    RosieStr sb;
    rosie_str_init(&sb, 768u);

    char spk_name[64] = "Guest";
    char spk_voice[48] = "";
    char spk_lang[16]  = "";
    bool allow_prof_list = (tout->effective_role == ROSIE_ROLE_OWNER ||
                            tout->effective_role == ROSIE_ROLE_TRUSTED);

    rosie_mutex_lock(&rt->mu);
    rt_reload_spk_locked(rt);
    rt_reload_iot_locked(rt);

    if (tout->turn_speaker[0]) {
        rosie_strlcpy(spk_name, tout->turn_speaker, sizeof(spk_name));
    } else if (rt->identity.session_owner[0]) {
        rosie_strlcpy(spk_name, rt->identity.session_owner, sizeof(spk_name));
    }
    if (tout->tts_voice[0]) rosie_strlcpy(spk_voice, tout->tts_voice, sizeof(spk_voice));
    if (tout->preferred_lang[0]) rosie_strlcpy(spk_lang, tout->preferred_lang, sizeof(spk_lang));

    const RosieSpeakerProfile *cp = rosie_spk_vault_find(&rt->spk_vault, spk_name, NULL);
    if (!cp && tout->effective_role == ROSIE_ROLE_OWNER) {
        cp = rosie_spk_vault_find_owner(&rt->spk_vault, NULL);
    }
    if (cp) {
        if (cp->name[0]) rosie_strlcpy(spk_name, cp->name, sizeof(spk_name));
        if (!spk_voice[0] && cp->tts_voice[0]) rosie_strlcpy(spk_voice, cp->tts_voice, sizeof(spk_voice));
        if (!spk_lang[0] && cp->preferred_lang[0]) rosie_strlcpy(spk_lang, cp->preferred_lang, sizeof(spk_lang));
    }

    const char *priv_mode = rt->identity.privacy.locked      ? "locked"
                          : rt->identity.privacy.incognito   ? "incognito"
                          : rt->identity.privacy.auto_hushed ? "auto_hushed"
                                                             : "normal";
    rosie_str_append_fmt(&sb, "active_speaker: %s (role=%s, voice=%s, lang=%s)\n",
                         spk_name,
                         rosie_role_name(tout->effective_role),
                         spk_voice[0] ? spk_voice : "default",
                         spk_lang[0] ? spk_lang : ((cur_lang && *cur_lang) ? cur_lang : "auto"));
    rosie_str_append_fmt(&sb, "privacy: mode=%s, auto_hush=%s, idle_lock_min=%lld\n",
                         priv_mode, rt->auto_hush_enabled ? "on" : "off",
                         (long long)(rt->identity.idle_lock_ms / 60000LL));

    if (!allow_prof_list) {
        rosie_str_append(&sb, "profiles: restricted\n");
    } else if (rt->spk_vault.count > 0u) {
        rosie_str_append_fmt(&sb, "profiles (%zu): ", rt->spk_vault.count);
        for (size_t i = 0u; i < rt->spk_vault.count && i < 8u; i++) {
            const RosieSpeakerProfile *p = &rt->spk_vault.items[i];
            if (!p->name[0]) continue;
            rosie_str_append_fmt(&sb, "%s%s(%s)", i > 0u ? ", " : "", p->name, rosie_role_name(p->role));
        }
        rosie_str_append_char(&sb, '\n');
    } else {
        rosie_str_append(&sb, "profiles (0): none enrolled\n");
    }

    if ((tout->authz.caps_mask & ROSIE_CAP_IOT) != 0u) {
        if (rt->iot_hub.enabled && rt->iot_hub.count > 0u) {
            rosie_str_append_fmt(&sb, "smart_home (%zu): ", rt->iot_hub.count);
            for (size_t i = 0u; i < rt->iot_hub.count && i < 12u; i++) {
                const RosieIotDevice *d = &rt->iot_hub.devices[i];
                const char *dn = d->name[0] ? d->name : d->id;
                rosie_str_append_fmt(&sb, "%s%s [%s]", i > 0u ? ", " : "", dn,
                                     rosie_iot_dev_kind_name(d->kind));
            }
            rosie_str_append_char(&sb, '\n');
        } else {
            rosie_str_append(&sb, "smart_home: none\n");
        }
    } else {
        rosie_str_append(&sb, "smart_home: restricted\n");
    }
    {
        char oscaps[256] = "";
        if (rosie_os_ctrl_format_caps(&rt->os_ctrl, oscaps, sizeof(oscaps)) > 0u) {
            rosie_str_append(&sb, oscaps);
            rosie_str_append_char(&sb, '\n');
        }
    }
    rosie_mutex_unlock(&rt->mu);

    /* Always inject compact authorized Drop-Vault inventory (`VAULT_FILES:`) when not incognito! */
    if (!tout->authz.incognito) {
        RosieVaultFileInfo vfiles[12];
        memset(vfiles, 0, sizeof(vfiles));
        const uint8_t *ek = rt->has_enc_key ? rt->enc_key : NULL;
        size_t vn = rosie_vault_rag_list_files(&tout->authz, ek, vfiles, 12u);
        if (vn > 0u) {
            char vinv[384] = "";
            if (rosie_vault_rag_format_inventory(vfiles, vn, vinv, sizeof(vinv)) > 0u) {
                rosie_str_append(&sb, vinv);
            }
        }
    }

    rosie_strlcpy(out, sb.data ? sb.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&sb);
    return written;
}

/* ---------- 5. Structured Self-Aware Intent Execution ---------- */

static bool rt_parse_known_dir(const char *s, RosieKnownDir *out) {
    if (!s || !*s || !out) return false;
    if (rosie_str_ieq(s, "home"))      { *out = ROSIE_KDIR_HOME; return true; }
    if (rosie_str_ieq(s, "desktop"))   { *out = ROSIE_KDIR_DESKTOP; return true; }
    if (rosie_str_ieq(s, "downloads")) { *out = ROSIE_KDIR_DOWNLOADS; return true; }
    if (rosie_str_ieq(s, "documents")) { *out = ROSIE_KDIR_DOCUMENTS; return true; }
    if (rosie_str_ieq(s, "pictures"))  { *out = ROSIE_KDIR_PICTURES; return true; }
    if (rosie_str_ieq(s, "music"))     { *out = ROSIE_KDIR_MUSIC; return true; }
    return false;
}

static void rt_exec_structured_intents(RosieRuntime *rt,
                                       RosieTurnOutcome *tout,
                                       const char *cur_lang,
                                       const char *utterance,
                                       bool *suppress_disk_io,
                                       RosieChatReply *rep) {
    bool is_tr = (cur_lang && (rosie_str_ieq(cur_lang, "tr") || strncmp(cur_lang, "tr-", 3) == 0));
    bool is_member = (tout->effective_role == ROSIE_ROLE_OWNER ||
                      tout->effective_role == ROSIE_ROLE_TRUSTED);

    if (rep->privacy_op[0]) {
        char op[32];
        rosie_strlcpy(op, rep->privacy_op, sizeof(op));
        rosie_str_trim_inplace(op);
        if (rosie_str_ieq(op, "incognito_on")) {
            rosie_mutex_lock(&rt->mu);
            rosie_privacy_set_incognito(&rt->identity.privacy, true);
            rosie_mutex_unlock(&rt->mu);
            if (suppress_disk_io) *suppress_disk_io = true;
            tout->authz.incognito = true;
            if (!rep->say[0]) {
                rosie_strlcpy(rep->say, is_tr ? "Gizli mod açıldı." : "Incognito mode is now on.", sizeof(rep->say));
            }
        } else if (rosie_str_ieq(op, "incognito_off")) {
            if (!is_member) {
                rosie_strlcpy(rep->say, is_tr ? "Gizli modu kapatmak için yetkili profil gerekiyor."
                                              : "Only the owner or a trusted profile can disable incognito mode.",
                              sizeof(rep->say));
            } else {
                rosie_mutex_lock(&rt->mu);
                rosie_privacy_set_incognito(&rt->identity.privacy, false);
                bool hushed = rt->identity.privacy.auto_hushed;
                rosie_mutex_unlock(&rt->mu);
                if (suppress_disk_io) *suppress_disk_io = hushed;
                tout->authz.incognito = hushed;
                if (!rep->say[0]) {
                    rosie_strlcpy(rep->say, is_tr ? "Gizli mod kapatıldı." : "Incognito mode is now off.", sizeof(rep->say));
                }
            }
        } else if (rosie_str_ieq(op, "lock") || rosie_str_ieq(op, "panic_lock")) {
            if (is_member) {
                rosie_runtime_panic_lock(rt);
                if (suppress_disk_io) *suppress_disk_io = true;
                tout->authz.incognito = true;
                if (!rep->say[0]) {
                    rosie_strlcpy(rep->say, is_tr ? "Rosie kilitlendi." : "Rosie is now locked.", sizeof(rep->say));
                }
            } else {
                rosie_strlcpy(rep->say, is_tr ? "Kilitlemek için yetkili profil gerekiyor."
                                              : "Only the owner or a trusted profile can lock Rosie.", sizeof(rep->say));
            }
        }
        return;
    }

    if (rep->profile_op[0]) {
        char op[96];
        rosie_strlcpy(op, rep->profile_op, sizeof(op));
        rosie_str_trim_inplace(op);
        if (strncmp(op, "rename:", 7) == 0 && is_member) {
            char new_nm[64];
            rosie_strlcpy(new_nm, op + 7, sizeof(new_nm));
            rosie_str_trim_inplace(new_nm);
            rosie_mutex_lock(&rt->mu);
            rt_reload_spk_locked(rt);
            const char *cur = tout->turn_speaker[0] ? tout->turn_speaker : rt->identity.session_owner;
            char old_nm[64];
            rosie_strlcpy(old_nm, (cur && *cur) ? cur : "You", sizeof(old_nm));
            bool ok = new_nm[0] && rosie_spk_vault_rename(&rt->spk_vault, old_nm, new_nm) &&
                      rosie_spk_vault_save(&rt->spk_vault, rt->spk_vault_path);
            if (ok) {
                rt->spk_vault_mtime_us = rosie_fs_mtime_us(rt->spk_vault_path);
                if (rosie_str_ieq(rt->identity.session_owner, old_nm)) {
                    rosie_strlcpy(rt->identity.session_owner, new_nm, sizeof(rt->identity.session_owner));
                }
                rosie_strlcpy(tout->turn_speaker, new_nm, sizeof(tout->turn_speaker));
                rosie_strlcpy(tout->authz.identity_id, new_nm, sizeof(tout->authz.identity_id));
            }
            rosie_mutex_unlock(&rt->mu);
            if (ok) {
                snprintf(rep->say, sizeof(rep->say),
                         is_tr ? "Profil adın %s olarak güncellendi." : "Renamed your profile to %s.",
                         new_nm);
            } else {
                rosie_strlcpy(rep->say, is_tr ? "Profil adı değiştirilemedi." : "I couldn't rename that profile.",
                              sizeof(rep->say));
            }
        } else if (rosie_str_ieq(op, "whoami")) {
            snprintf(rep->say, sizeof(rep->say),
                     is_tr ? "Şu an %s (%s) olarak konuşuyorsun."
                           : "You are speaking as %s (%s).",
                     tout->turn_speaker[0] ? tout->turn_speaker : "Guest",
                     rosie_role_name(tout->effective_role));
        }
        return;
    }

    if (rep->vault_op[0]) {
        char op[256];
        rosie_strlcpy(op, rep->vault_op, sizeof(op));
        rosie_str_trim_inplace(op);
        if (strncmp(op, "search:", 7) == 0) {
            const char *q = op + 7;
            while (*q == ' ') q++;
            char vctx[2048] = "";
            const uint8_t *ek = rt->has_enc_key ? rt->enc_key : NULL;
            size_t vn = rosie_runtime_vault_search_or_overview(&tout->authz, ek, q, vctx, sizeof(vctx));
            if (vn > 0u && rt->host.llm_chat) {
                static const char *const k_vsynth =
                    "Answer the user's question naturally in 2 to 4 concise spoken sentences using ONLY the provided vault context. "
                    "Never read raw code, syntax, or markdown aloud. Reply in plain spoken text in the user's language.";
                char sprompt[2600];
                char sraw[1024] = "";
                snprintf(sprompt, sizeof(sprompt), "%s\n\nUSER_QUESTION: %.320s\n",
                         vctx, (utterance && *utterance) ? utterance : q);
                if (rt->host.llm_chat(rt->host.ctx, k_vsynth, sprompt, sraw, sizeof(sraw)) && sraw[0]) {
                    RosieChatReply tmp;
                    if (rosie_chat_parse_reply(sraw, &tmp) && tmp.say[0]) {
                        rosie_strlcpy(rep->say, tmp.say, sizeof(rep->say));
                    } else {
                        rosie_chat_sanitize_speech(sraw, rep->say, sizeof(rep->say));
                    }
                    return;
                }
            }
            if (vn == 0u) {
                rosie_strlcpy(rep->say,
                              is_tr ? "Kişisel kasanda kayıtlı bir dosya bulamadım."
                                    : "Your personal vault doesn't have any readable files yet.",
                              sizeof(rep->say));
            }
        } else if (rosie_str_ieq(op, "open_private") || rosie_str_ieq(op, "open_shared")) {
            bool shared = rosie_str_ieq(op, "open_shared");
            const char *sub = shared ? "everyone"
                                     : (tout->authz.role == ROSIE_ROLE_OWNER
                                            ? "owner"
                                            : rosie_authz_canon_identity(tout->authz.identity_id, tout->authz.role));
            char vpath[640];
            snprintf(vpath, sizeof(vpath), "%s/files/%.64s", tout->authz.data_dir, (sub && *sub) ? sub : "owner");
            if (!shared && tout->authz.role == ROSIE_ROLE_OWNER &&
                tout->authz.identity_id[0] && !rosie_str_ieq(tout->authz.identity_id, "owner")) {
                char alt_path[640];
                snprintf(alt_path, sizeof(alt_path), "%s/files/%.64s", tout->authz.data_dir, tout->authz.identity_id);
                if (!rosie_fs_exists(vpath) && rosie_fs_exists(alt_path)) {
                    rosie_strlcpy(vpath, alt_path, sizeof(vpath));
                }
            }
            (void)rosie_fs_mkdir_p(vpath);
            char canon[512] = "";
            if (rosie_authz_check_path(&tout->authz, vpath, ROSIE_OP_READ, canon, sizeof(canon), NULL, 0u) == ROSIE_AUTHZ_ALLOW &&
                rosie_os_open_folder(canon)) {
                if (!rep->say[0]) {
                    rosie_strlcpy(rep->say, shared ? "Opening shared vault folder." : "Opening private vault folder.", sizeof(rep->say));
                }
            } else {
                rosie_strlcpy(rep->say, "I couldn't open that vault folder.", sizeof(rep->say));
            }
        }
        return;
    }

    if (rep->os_op[0]) {
        char op[256];
        rosie_strlcpy(op, rep->os_op, sizeof(op));
        rosie_str_trim_inplace(op);
        if (strncmp(op, "deeplink:", 9) == 0) {
            RosieActionReq req;
            RosieActionRes res;
            memset(&req, 0, sizeof(req));
            memset(&res, 0, sizeof(res));
            rosie_strlcpy(req.verb, "os.deep_link", sizeof(req.verb));
            rosie_strlcpy(req.arg1, op + 9, sizeof(req.arg1));
            if (!rosie_action_bus_dispatch(&rt->action_bus, &tout->authz, &req, &res) || !res.ok) {
                rosie_strlcpy(rep->say, res.error[0] ? res.error : "Could not open that settings page.", sizeof(rep->say));
            }
        } else if (strncmp(op, "known_dir:", 10) == 0) {
            RosieKnownDir kd = ROSIE_KDIR_HOME;
            char dir[512] = "";
            if (rt_parse_known_dir(op + 10, &kd) && rosie_os_known_dir(kd, dir, sizeof(dir)) &&
                (tout->authz.caps_mask & ROSIE_CAP_DESKTOP_ACT) && rosie_os_open_folder(dir)) {
                if (!rep->say[0]) rosie_strlcpy(rep->say, "Opened folder.", sizeof(rep->say));
            } else {
                rosie_strlcpy(rep->say, "Could not open that folder.", sizeof(rep->say));
            }
        } else if (strncmp(op, "app:", 4) == 0) {
            RosieOsActionResult ores;
            if (!rosie_os_launch_app(&rt->os_actions, &tout->authz, op + 4, &ores)) {
                rosie_strlcpy(rep->say, ores.error[0] ? ores.error : "Could not launch that application.", sizeof(rep->say));
            } else if (!rep->say[0]) {
                rosie_strlcpy(rep->say, ores.output, sizeof(rep->say));
            }
        } else if (strncmp(op, "sys:", 4) == 0) {
            char spec[256];
            rosie_strlcpy(spec, op + 4, sizeof(spec));
            rosie_str_trim_inplace(spec);
            char *p1 = strchr(spec, '|');
            char *p2 = NULL;
            if (p1) {
                *p1++ = '\0';
                p2 = strchr(p1, '|');
                if (p2) *p2++ = '\0';
            }
            RosieActionReq req;
            RosieActionRes res;
            memset(&req, 0, sizeof(req));
            memset(&res, 0, sizeof(res));
            rosie_strlcpy(req.verb, spec, sizeof(req.verb));
            if (p1 && *p1) rosie_strlcpy(req.arg1, p1, sizeof(req.arg1));
            if (p2 && *p2) rosie_strlcpy(req.arg2, p2, sizeof(req.arg2));
            bool ok = rosie_action_bus_dispatch(&rt->action_bus, &tout->authz, &req, &res);
            if (res.authz == ROSIE_AUTHZ_NEEDS_TIER2) {
                rosie_strlcpy(rep->say,
                              is_tr ? "Bu sistem işlemi için açık onay gerekiyor."
                                    : "That system action requires explicit confirmation before I run it.",
                              sizeof(rep->say));
            } else if (res.authz == ROSIE_AUTHZ_DENY) {
                rosie_strlcpy(rep->say,
                              res.error[0] ? res.error
                                           : (is_tr ? "Bu sistem işlemi için yetki gerekiyor."
                                                    : "That system action is not permitted for the active profile."),
                              sizeof(rep->say));
            } else if (!ok) {
                rosie_strlcpy(rep->say, res.error[0] ? res.error : "That system command failed.", sizeof(rep->say));
            } else if (res.output[0]) {
                rosie_strlcpy(rep->say, res.output, sizeof(rep->say));
            }
        }
        return;
    }

    if (rep->iot_op[0]) {
        char op[160];
        rosie_strlcpy(op, rep->iot_op, sizeof(op));
        rosie_str_trim_inplace(op);
        char *bar = strchr(op, '|');
        if (bar) {
            *bar = '\0';
            const char *dev = op;
            const char *act = bar + 1;
            RosieActionReq req;
            RosieActionRes res;
            memset(&req, 0, sizeof(req));
            memset(&res, 0, sizeof(res));
            rosie_strlcpy(req.verb, "iot.execute", sizeof(req.verb));
            rosie_strlcpy(req.arg1, dev, sizeof(req.arg1));
            rosie_strlcpy(req.arg2, act, sizeof(req.arg2));
            rosie_mutex_lock(&rt->mu);
            rt_reload_iot_locked(rt);
            bool ok = rosie_action_bus_dispatch(&rt->action_bus, &tout->authz, &req, &res);
            rosie_mutex_unlock(&rt->mu);
            if (!ok || !res.ok) {
                rosie_strlcpy(rep->say, res.error[0] ? res.error : "Could not control that smart-home device.", sizeof(rep->say));
            } else if (!rep->say[0] && res.output[0]) {
                rosie_strlcpy(rep->say, res.output, sizeof(rep->say));
            }
        }
    }
}

/* ---------- 6. End-to-End Portable Chat Turn ---------- */

bool rosie_runtime_chat_turn(RosieRuntime *rt,
                             const float *pcm_opt,
                             size_t n_samples,
                             const char *utterance,
                             const char *lang_opt,
                             RosieSpeakerEncoder *spk_enc_opt,
                             RosieChatReply *reply_out,
                             RosieTurnOutcome *outcome_out_opt) {
    if (!rt || !rt->initialized || !utterance || !*utterance || !reply_out) return false;
    memset(reply_out, 0, sizeof(*reply_out));
    const char *cur_lang = (lang_opt && *lang_opt) ? lang_opt : "en";

    /* 1. Biometric speaker identification (with VAD silence trimming!) + Auto-Hush */
    RosieSpkIdResult id_res;
    memset(&id_res, 0, sizeof(id_res));
    bool has_id = false;
    bool hushed = false;
    if (rt->auto_hush_enabled && rt->host.is_sensitive_window) {
        hushed = rt->host.is_sensitive_window(rt->host.ctx, NULL, 0u);
    }

    rosie_mutex_lock(&rt->mu);
    rt_reload_spk_locked(rt);
    rt_reload_iot_locked(rt);
    rt->identity.privacy.auto_hushed = hushed;

    int64_t now_ms = rosie_time_monotonic_us() / 1000LL;
    if (pcm_opt && n_samples > 0u && spk_enc_opt && rt->spk_vault.count > 0u) {
        (void)rosie_spk_identify_pcm_ex(spk_enc_opt, &rt->spk_vault, pcm_opt, n_samples,
                                        rosie_spk_antispoof_heuristic, NULL, &id_res);
        has_id = true;
    } else if (!pcm_opt && rt->pending_remote_spk_valid &&
               now_ms >= rt->pending_remote_spk_ts_ms &&
               (now_ms - rt->pending_remote_spk_ts_ms) <= 10000LL) {
        id_res = rt->pending_remote_spk;
        rt->pending_remote_spk_valid = false;
        has_id = true;
    }
    time_t now_t = time(NULL);
    struct tm tm_loc;
    memset(&tm_loc, 0, sizeof(tm_loc));
#ifdef _WIN32
    localtime_s(&tm_loc, &now_t);
#else
    localtime_r(&now_t, &tm_loc);
#endif
    RosieTurnInput tin;
    memset(&tin, 0, sizeof(tin));
    tin.spk            = has_id ? &id_res : NULL;
    tin.utterance_text = utterance;
    tin.local_hour     = tm_loc.tm_hour;
    tin.now_ms         = now_ms;
    RosieTurnOutcome tout;
    rosie_identity_eval_turn(&rt->identity, &tin, &tout);
    rt->last_outcome = tout;

    if (!rosie_chat_is_active(&rt->chat)) {
        rosie_chat_resume_or_start(&rt->chat, cur_lang, 180u);
    }
    rosie_chat_append(&rt->chat, ROSIE_CHAT_ROLE_USER, utterance);
    rosie_chat_set_phase(&rt->chat, ROSIE_CHAT_PHASE_THINKING);
    bool suppress_disk = (tout.authz.incognito || hushed);
    rosie_mutex_unlock(&rt->mu);

    if (outcome_out_opt) *outcome_out_opt = tout;

    /* 2. ActionBus fast-path dispatch (RAG results captured for LLM synthesis, never dumped raw) */
    bool ok = false;
    char fast_rag_ctx[2048] = "";
    rosie_mutex_lock(&rt->mu);
    RosieRouteDecision route;
    rosie_action_bus_route(&rt->action_bus, utterance, &route);
    if (route.kind == ROSIE_ROUTE_FAST_PATH && route.verb[0]) {
        bool is_rag = (rosie_str_ieq(route.verb, "vault.search") || rosie_str_ieq(route.verb, "chat.search"));
        if (!is_rag || !suppress_disk) {
            RosieActionReq areq;
            RosieActionRes ares;
            memset(&areq, 0, sizeof(areq));
            memset(&ares, 0, sizeof(ares));
            rosie_strlcpy(areq.verb, route.verb, sizeof(areq.verb));
            rosie_strlcpy(areq.arg1, route.arg1, sizeof(areq.arg1));
            rosie_strlcpy(areq.arg2, route.arg2, sizeof(areq.arg2));
            if (rosie_action_bus_dispatch(&rt->action_bus, &tout.authz, &areq, &ares) &&
                ares.ok && ares.output[0]) {
                if (is_rag) {
                    rosie_strlcpy(fast_rag_ctx, ares.output, sizeof(fast_rag_ctx));
                } else {
                    rosie_strlcpy(reply_out->say, ares.output, sizeof(reply_out->say));
                    ok = true;
                }
            }
        }
    }
    rosie_mutex_unlock(&rt->mu);

    /* 3. Assemble Grounded Context + Self-State + LLM Turn */
    if (!ok && rt->host.llm_chat) {
        char dctx[768] = "";
        if (rt->host.desktop_ctx) rt->host.desktop_ctx(rt->host.ctx, utterance, dctx, sizeof(dctx));

        char umem[3072] = "";
        if (!suppress_disk) {
            if ((tout.authz.caps_mask & ROSIE_CAP_MEMORY_PRIVATE) != 0u) {
                rosie_mutex_lock(&rt->mu);
                (void)rosie_usermem_format_prompt(&rt->user_mem, umem, 480u);
                rosie_mutex_unlock(&rt->mu);
            }
            char smem[512] = "";
            if (rosie_chat_store_mem_format_prompt(&rt->chat_store, &tout.authz, smem, sizeof(smem)) > 0u) {
                size_t u = strlen(umem);
                if (u + 2u < sizeof(umem)) {
                    snprintf(umem + u, sizeof(umem) - u, "%s%s", u > 0u ? "\n\n" : "", smem);
                }
            }
            if (fast_rag_ctx[0]) {
                size_t u = strlen(umem);
                if (u + 4u < sizeof(umem)) {
                    snprintf(umem + u, sizeof(umem) - u, "%sRETRIEVED_CONTEXT:\n%s",
                             u > 0u ? "\n\n" : "", fast_rag_ctx);
                }
            } else {
                char vrag[1280] = "";
                const uint8_t *ek = rt->has_enc_key ? rt->enc_key : NULL;
                if (rosie_runtime_vault_search_or_overview(&tout.authz, ek, utterance, vrag, sizeof(vrag)) > 0u) {
                    size_t u = strlen(umem);
                    if (u + 2u < sizeof(umem)) {
                        snprintf(umem + u, sizeof(umem) - u, "%s%s", u > 0u ? "\n\n" : "", vrag);
                    }
                }
            }
        }

        char self_ctx[1024] = "";
        rosie_runtime_build_self_state(rt, &tout, cur_lang, self_ctx, sizeof(self_ctx));

        char *prompt = (char *)calloc(1u, 8192u);
        char *raw    = (char *)calloc(1u, 2048u);
        if (prompt && raw) {
            rosie_mutex_lock(&rt->mu);
            RosieChatSession prior = rt->chat;
            if (prior.turn_count > 0u) prior.turn_count--;
            rosie_chat_build_prompt_ctx_ex(&prior, utterance, NULL,
                                           dctx[0] ? dctx : NULL,
                                           umem[0] ? umem : NULL,
                                           self_ctx[0] ? self_ctx : NULL,
                                           NULL, prompt, 8192u);
            rosie_mutex_unlock(&rt->mu);

            ok = rt->host.llm_chat(rt->host.ctx, rosie_chat_system_prompt(), prompt, raw, 2048u) &&
                 rosie_chat_parse_reply(raw, reply_out);

            if (ok && reply_out->look_cursor && rt->host.look_screen) {
                char vis[1024] = "";
                if (rt->host.look_screen(rt->host.ctx, utterance, vis, sizeof(vis)) && vis[0]) {
                    rosie_mutex_lock(&rt->mu);
                    prior = rt->chat;
                    if (prior.turn_count > 0u) prior.turn_count--;
                    rosie_chat_build_prompt_ctx_ex(&prior, utterance, NULL,
                                                   dctx[0] ? dctx : NULL,
                                                   umem[0] ? umem : NULL,
                                                   self_ctx[0] ? self_ctx : NULL,
                                                   vis, prompt, 8192u);
                    rosie_mutex_unlock(&rt->mu);
                    RosieChatReply vrep;
                    if (rt->host.llm_chat(rt->host.ctx, rosie_chat_system_prompt(), prompt, raw, 2048u) &&
                        rosie_chat_parse_reply(raw, &vrep) && !rosie_chat_reply_is_look_filler(&vrep)) {
                        *reply_out = vrep;
                        reply_out->look_cursor = true;
                    } else {
                        rosie_chat_sanitize_speech(vis, reply_out->say, sizeof(reply_out->say));
                    }
                }
            }
        }
        free(prompt);
        free(raw);
    }

    if (!ok) return false;

    /* 4. Deterministic personal-fact capture ("My name is Polat") + explicit remember/forget */
    if (!suppress_disk && (tout.authz.caps_mask & ROSIE_CAP_MEMORY_PRIVATE) != 0u) {
        char fk[32] = "", fv[64] = "";
        if (rosie_runtime_extract_personal_fact(utterance, fk, sizeof(fk), fv, sizeof(fv))) {
            char note[112];
            snprintf(note, sizeof(note), "%s=%s", fk, fv);
            rosie_mutex_lock(&rt->mu);
            if (rosie_usermem_remember_note(&rt->user_mem, note)) {
                (void)rosie_usermem_save(&rt->user_mem);
            }
            rosie_mutex_unlock(&rt->mu);
            (void)rosie_chat_store_mem_remember(&rt->chat_store, &tout.authz, ROSIE_SCOPE_PRIVATE, fk, fv);
        }
        if (reply_out->remember[0] || reply_out->forget[0]) {
            rosie_mutex_lock(&rt->mu);
            bool dirty = false;
            if (reply_out->remember[0] && rosie_usermem_remember_note(&rt->user_mem, reply_out->remember)) dirty = true;
            if (reply_out->forget[0] && rosie_usermem_forget(&rt->user_mem, reply_out->forget) > 0u) dirty = true;
            if (dirty) (void)rosie_usermem_save(&rt->user_mem);
            rosie_mutex_unlock(&rt->mu);
            if (reply_out->remember[0]) {
                (void)rosie_chat_store_mem_remember(&rt->chat_store, &tout.authz,
                                                    ROSIE_SCOPE_PRIVATE, "note", reply_out->remember);
            }
            if (reply_out->forget[0]) {
                (void)rosie_chat_store_mem_forget(&rt->chat_store, &tout.authz,
                                                  ROSIE_SCOPE_PRIVATE, reply_out->forget);
            }
        }
    }

    /* 5. Structured self-aware intents (privacy / profile / vault / os / iot) */
    if (reply_out->privacy_op[0] || reply_out->profile_op[0] || reply_out->vault_op[0] ||
        reply_out->os_op[0] || reply_out->iot_op[0]) {
        rt_exec_structured_intents(rt, &tout, cur_lang, utterance, &suppress_disk, reply_out);
        if (outcome_out_opt) *outcome_out_opt = tout;
    }

    /* 6. Encrypted Scoped ChatStore logging & session update */
    if (!suppress_disk && (tout.authz.caps_mask & ROSIE_CAP_CHAT) != 0u) {
        char sid[64] = "";
        rosie_mutex_lock(&rt->mu);
        if (!rt->active_session_id[0] ||
            !rosie_str_ieq(rt->active_session_owner, tout.authz.identity_id)) {
            if (rosie_chat_store_create_session(&rt->chat_store, &tout.authz,
                                                utterance, rt->active_session_id)) {
                rosie_strlcpy(rt->active_session_owner, tout.authz.identity_id,
                              sizeof(rt->active_session_owner));
            }
        }
        rosie_strlcpy(sid, rt->active_session_id, sizeof(sid));
        rosie_mutex_unlock(&rt->mu);
        if (sid[0]) {
            const char *spk_lbl = tout.turn_speaker[0] ? tout.turn_speaker : tout.authz.identity_id;
            (void)rosie_chat_store_append_msg(&rt->chat_store, &tout.authz, sid, "user", spk_lbl, utterance, NULL);
            (void)rosie_chat_store_append_msg(&rt->chat_store, &tout.authz, sid, "assistant", "Rosie", reply_out->say, NULL);
        }
    }

    rosie_mutex_lock(&rt->mu);
    rosie_chat_append(&rt->chat, ROSIE_CHAT_ROLE_ASSISTANT, reply_out->say);
    if (reply_out->end_chat) rosie_chat_end(&rt->chat);
    else                     rosie_chat_set_phase(&rt->chat, ROSIE_CHAT_PHASE_SPEAKING);
    rosie_mutex_unlock(&rt->mu);
    return true;
}

bool rosie_runtime_identify_remote_pcm(RosieRuntime        *rt,
                                       RosieSpeakerEncoder *enc,
                                       const float         *pcm_16k,
                                       size_t               n_samples,
                                       bool                 is_owner_conn,
                                       bool                 device_trusted_owner,
                                       bool                 is_chat_session,
                                       RosieSpkIdResult    *spk_out_opt) {
    if (spk_out_opt) memset(spk_out_opt, 0, sizeof(*spk_out_opt));
    if (!rt || !rt->initialized || !pcm_16k || n_samples < 16000u) return false;

    RosieSpkIdResult spk_res;
    memset(&spk_res, 0, sizeof(spk_res));

    rosie_mutex_lock(&rt->mu);
    rt_reload_spk_locked(rt);
    if (enc && rt->spk_vault.count > 0u) {
        (void)rosie_spk_identify_pcm_ex(enc, &rt->spk_vault, pcm_16k, n_samples,
                                        rosie_spk_antispoof_heuristic, NULL, &spk_res);
    }
    if (device_trusted_owner && is_owner_conn) {
        bool other_confirmed = (spk_res.tier == ROSIE_SPK_MATCH_HIGH &&
                                spk_res.role != ROSIE_ROLE_OWNER &&
                                spk_res.name[0] != '\0');
        if (!other_confirmed) {
            const RosieSpeakerProfile *own = rosie_spk_vault_find_owner(&rt->spk_vault, NULL);
            rosie_strlcpy(spk_res.name, (own && own->name[0]) ? own->name : "You", sizeof(spk_res.name));
            spk_res.role            = ROSIE_ROLE_OWNER;
            spk_res.tier            = ROSIE_SPK_MATCH_HIGH;
            spk_res.spoof_suspected = false;
            spk_res.overlap         = false;
            if (spk_res.duration_s < 1.5f) spk_res.duration_s = 1.5f;
            if (own && own->preferred_lang[0]) {
                rosie_strlcpy(spk_res.preferred_lang, own->preferred_lang, sizeof(spk_res.preferred_lang));
            }
            if (own && own->tts_voice[0]) {
                rosie_strlcpy(spk_res.tts_voice, own->tts_voice, sizeof(spk_res.tts_voice));
            }
        }
    }

    int64_t now_ms = rosie_time_monotonic_us() / 1000LL;
    if (is_chat_session) {
        rt->pending_remote_spk       = spk_res;
        rt->pending_remote_spk_ts_ms = now_ms;
        rt->pending_remote_spk_valid = true;
    } else {
        time_t now_t = time(NULL);
        struct tm tm_loc;
        memset(&tm_loc, 0, sizeof(tm_loc));
#ifdef _WIN32
        localtime_s(&tm_loc, &now_t);
#else
        localtime_r(&now_t, &tm_loc);
#endif
        RosieTurnInput tin;
        memset(&tin, 0, sizeof(tin));
        tin.spk        = &spk_res;
        tin.local_hour = tm_loc.tm_hour;
        tin.now_ms     = now_ms;
        RosieTurnOutcome tout;
        rosie_identity_eval_turn(&rt->identity, &tin, &tout);
        rt->last_outcome = tout;
    }
    rosie_mutex_unlock(&rt->mu);

    if (spk_out_opt) *spk_out_opt = spk_res;
    return true;
}

size_t rosie_runtime_enroll_speaker_pcm(RosieRuntime        *rt,
                                        RosieSpeakerEncoder *enc,
                                        const char          *profile_name,
                                        const float         *pcm_16k,
                                        size_t               n_samples,
                                        char                *detail_out,
                                        size_t               detail_cap) {
    if (detail_out && detail_cap > 0u) detail_out[0] = '\0';
    if (!rt || !rt->initialized || !enc || !profile_name || !*profile_name ||
        !pcm_16k || n_samples < 16000u) {
        if (detail_out && detail_cap > 0u) {
            rosie_strlcpy(detail_out, "ERR:Invalid enrollment audio or encoder unavailable", detail_cap);
        }
        return 0u;
    }
    rosie_mutex_lock(&rt->mu);
    rt_reload_spk_locked(rt);
    size_t enrolled = rosie_spk_enroll_pcm(enc, &rt->spk_vault, profile_name, pcm_16k, n_samples);
    bool saved = false;
    if (enrolled > 0u && rt->spk_vault_path[0]) {
        saved = rosie_spk_vault_save(&rt->spk_vault, rt->spk_vault_path);
        if (saved) rt->spk_vault_mtime_us = rosie_fs_mtime_us(rt->spk_vault_path);
    }
    rosie_mutex_unlock(&rt->mu);

    if (detail_out && detail_cap > 0u) {
        if (enrolled > 0u && saved) {
            snprintf(detail_out, detail_cap, "OK:%zu", enrolled);
        } else if (enrolled > 0u) {
            rosie_strlcpy(detail_out, "ERR:Failed to persist speaker vault", detail_cap);
        } else {
            rosie_strlcpy(detail_out, "ERR:Speak clearly for 3 to 5 seconds closer to the mic", detail_cap);
        }
    }
    return saved ? enrolled : 0u;
}
