/* Internal Linux Agent Helpers: Thread-Safe Env Spawner, Privacy Redaction,
 * Mtime-Cached Vault/Meeting Index, and Dormant-Until-Configured Local IoT Runtime.
 *
 * Header-only internal module included exclusively by `src/cu/agent_linux.c`.
 * Zero GLib/process-env mutations from worker threads (`g_setenv` is NEVER called).
 */
#ifndef ROSIE_CU_AGENT_PRIVACY_ENV_H
#define ROSIE_CU_AGENT_PRIVACY_ENV_H

#include "compositor/compositor.h"
#include "core/rosie_base.h"
#include "core/rosie_iot.h"
#include "core/rosie_meeting.h"
#include "core/rosie_pqc.h"
#include "core/rosie_privacy.h"
#include "core/rosie_vault_rag.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <netdb.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---------- 1. Thread-Safe Hyprland Signature & Subprocess Helpers (C-14) ---------- */

static pthread_mutex_t g_agent_hypr_sig_mu = PTHREAD_MUTEX_INITIALIZER;
static char            g_agent_hypr_sig[128] = "";
static int64_t         g_agent_hypr_sig_ts_us = 0;

/* Discover Hyprland instance signature without mutating process `environ` (`g_setenv` is unsafe
 * on worker threads!). Re-checks runtime dir at most once every 5 seconds when env is absent. */
static bool agent_resolve_hyprland_sig(char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const char *env_sig = g_getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (env_sig && *env_sig) {
        rosie_strlcpy(out, env_sig, cap);
        return true;
    }

    int64_t now = rosie_time_monotonic_us();
    pthread_mutex_lock(&g_agent_hypr_sig_mu);
    if (g_agent_hypr_sig[0] && (now - g_agent_hypr_sig_ts_us) < 5000000LL) {
        rosie_strlcpy(out, g_agent_hypr_sig, cap);
        pthread_mutex_unlock(&g_agent_hypr_sig_mu);
        return true;
    }
    pthread_mutex_unlock(&g_agent_hypr_sig_mu);

    char found[128] = "";
    const char *rt = g_get_user_runtime_dir();
    if (rt && *rt) {
        g_autofree char *hdir = g_build_filename(rt, "hypr", NULL);
        GDir *d = g_dir_open(hdir, 0, NULL);
        if (d) {
            const char *ent = NULL;
            while ((ent = g_dir_read_name(d)) != NULL) {
                g_autofree char *sock = g_build_filename(hdir, ent, ".socket.sock", NULL);
                if (g_file_test(sock, G_FILE_TEST_EXISTS)) {
                    rosie_strlcpy(found, ent, sizeof(found));
                    break;
                }
            }
            g_dir_close(d);
        }
    }

    pthread_mutex_lock(&g_agent_hypr_sig_mu);
    rosie_strlcpy(g_agent_hypr_sig, found, sizeof(g_agent_hypr_sig));
    g_agent_hypr_sig_ts_us = now;
    pthread_mutex_unlock(&g_agent_hypr_sig_mu);

    if (found[0]) {
        rosie_strlcpy(out, found, cap);
        return true;
    }
    return false;
}

/* Build a per-child envp array with HYPRLAND_INSTANCE_SIGNATURE injected if not already in env.
 * Caller frees via `g_strfreev()` (returns NULL when parent environment is already sufficient). */
static gchar **agent_build_hypr_envp_opt(void) {
    if (g_getenv("HYPRLAND_INSTANCE_SIGNATURE") != NULL) return NULL;
    char sig[128] = "";
    if (!agent_resolve_hyprland_sig(sig, sizeof(sig)) || !sig[0]) return NULL;
    gchar **envp = g_get_environ();
    return g_environ_setenv(envp, "HYPRLAND_INSTANCE_SIGNATURE", sig, FALSE);
}

static char *agent_spawn_capture_stdout_ex(const char *const *argv,
                                           bool need_hypr_env,
                                           int *exit_code_out) {
    GError *err = NULL;
    gchar *out = NULL;
    gchar *errout = NULL;
    gint status = 0;
    if (exit_code_out) *exit_code_out = -1;
    gchar **envp = need_hypr_env ? agent_build_hypr_envp_opt() : NULL;
    gboolean ok = g_spawn_sync(NULL, (char **)argv, envp, G_SPAWN_SEARCH_PATH,
                               NULL, NULL, &out, &errout, &status, &err);
    g_strfreev(envp);
    if (err) g_error_free(err);
    if (errout) {
        if ((!out || !*out) && *errout) {
            g_free(out);
            out = errout;
            errout = NULL;
        } else {
            g_free(errout);
        }
    }
    if (!ok) {
        g_free(out);
        return NULL;
    }
    if (exit_code_out) *exit_code_out = WIFEXITED(status) ? WEXITSTATUS(status) : status;
    return out;
}

static char *agent_spawn_curl_with_stdin_config(const char *const *argv,
                                                const char *stdin_cfg,
                                                int *exit_code_out) {
    if (exit_code_out) *exit_code_out = -1;
    int in_pipe[2] = { -1, -1 };
    int out_pipe[2] = { -1, -1 };
    if (pipe2(in_pipe, O_CLOEXEC) != 0) return NULL;
    if (pipe2(out_pipe, O_CLOEXEC) != 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        return NULL;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        return NULL;
    }
    if (pid == 0) {
        (void)dup2(in_pipe[0], STDIN_FILENO);
        (void)dup2(out_pipe[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (devnull >= 0) {
            (void)dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);

    if (stdin_cfg && *stdin_cfg) {
        size_t len = strlen(stdin_cfg);
        size_t off = 0u;
        while (off < len) {
            ssize_t nw = write(in_pipe[1], stdin_cfg + off, len - off);
            if (nw > 0) {
                off += (size_t)nw;
            } else if (nw < 0 && errno == EINTR) {
                continue;
            } else {
                break;
            }
        }
    }
    close(in_pipe[1]);

    GString *acc = g_string_new(NULL);
    char buf[1024];
    for (;;) {
        ssize_t nr = read(out_pipe[0], buf, sizeof(buf));
        if (nr > 0) {
            g_string_append_len(acc, buf, nr);
            if (acc->len > 512u * 1024u) break;
        } else if (nr == 0) {
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    close(out_pipe[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (exit_code_out) *exit_code_out = WIFEXITED(status) ? WEXITSTATUS(status) : status;
    return g_string_free(acc, FALSE);
}

/* ---------- 2. Privacy, Redaction & Sensitive URL/Window Guards (H-10 / PV-15) ---------- */

static bool agent_debug_logs_enabled(void) {
    const char *v = g_getenv("ROSIE_DEBUG_AGENT");
    return (v != NULL && (v[0] == '1' || v[0] == 'y' || v[0] == 'Y' || v[0] == 't' || v[0] == 'T'));
}

static void agent_redact_snippet(const char *in, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return;
    out[0] = '\0';
    if (!in || !*in) return;
    uint32_t red_cnt = 0u;
    (void)rosie_privacy_redact_text(in, out, out_cap, &red_cnt);
    for (char *p = out; *p; p++) {
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    }
}

static bool agent_url_is_sensitive(const char *url) {
    if (!url || !*url) return false;
    char *low = rosie_utf8_tolower(url);
    if (!low) return false;
    static const char *const k_sens_url_tokens[] = {
        "login", "log-in", "signin", "sign-in", "oauth", "openid", "sso",
        "passwd", "password", "passkey", "2fa", "totp", "mfa",
        "bank", "banking", "billing", "checkout", "payment", "wallet",
        "vault", "bitwarden", "1password", "keepass", "lastpass", "dashlane",
        "keychain", "secrets", "credentials", "api-keys", "apikey", "token",
        "account/security", "accounts.google.com", "login.microsoftonline",
        "auth0.com", "okta.com", "paypal.com", "stripe.com/payments"
    };
    bool sens = false;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_sens_url_tokens); i++) {
        if (strstr(low, k_sens_url_tokens[i]) != NULL) {
            sens = true;
            break;
        }
    }
    free(low);
    return sens;
}

static bool agent_active_window_is_sensitive(char *reason_out, size_t reason_cap) {
    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    bool sens = rosie_privacy_is_sensitive_window(wctx.app_class, wctx.title, reason_out, reason_cap);
    vox_compositor_clear(&wctx);
    return sens;
}

static bool agent_secure_runtime_dir(char *out, size_t cap) {
    if (!out || cap < 32u) return false;
    out[0] = '\0';
    const char *rt = g_get_user_runtime_dir();
    if (rt && *rt) {
        snprintf(out, cap, "%s/rosie-agent", rt);
    } else {
        snprintf(out, cap, "/tmp/rosie-agent-%lu", (unsigned long)getuid());
    }
    (void)g_mkdir_with_parents(out, 0700);
    struct stat st;
    if (lstat(out, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid()) {
        out[0] = '\0';
        return false;
    }
    (void)chmod(out, 0700);
    return true;
}

static char *agent_default_data_dir(void) {
    const char *xdg = g_getenv("XDG_DATA_HOME");
    if (xdg && *xdg) return g_build_filename(xdg, "rosie", NULL);
    const char *home = g_get_home_dir();
    return g_build_filename(home ? home : ".", ".local", "share", "rosie", NULL);
}

static void agent_write_atomic_private(const char *path, const char *data) {
    if (!path || !*path || !data) return;
    g_autofree char *dir = g_path_get_dirname(path);
    if (dir && *dir) {
        (void)g_mkdir_with_parents(dir, 0700);
        (void)chmod(dir, 0700);
    }
    (void)rosie_fs_write_atomic_mode(path, data, strlen(data), 0600u);
}

/* ---------- 3. Mtime-Cached Drop-Vault & Meeting Index (H-20) ---------- */

#define AGENT_RAG_CACHE_SLOTS 8u

typedef struct {
    bool     valid;
    uint64_t query_hash;
    uint64_t dir_sig;
    char     identity[64];
    char     context[1480];
} AgentRagCacheEntry;

typedef struct {
    pthread_mutex_t    mu;
    bool               inited;
    /* Directory signature memoization (avoid walking empty or unchanged dirs every turn) */
    char               mtg_dir[512];
    int64_t            mtg_dir_mtime_us;
    uint64_t           mtg_dir_sig;
    size_t             mtg_file_count;
    int64_t            mtg_stat_ts_us;
    AgentRagCacheEntry mtg_ring[AGENT_RAG_CACHE_SLOTS];
    uint32_t           mtg_ring_next;

    char               drop_identity[64];
    int64_t            drop_priv_mtime_us;
    int64_t            drop_shared_mtime_us;
    uint64_t           drop_dir_sig;
    size_t             drop_file_count;
    int64_t            drop_stat_ts_us;
    AgentRagCacheEntry drop_ring[AGENT_RAG_CACHE_SLOTS];
    uint32_t           drop_ring_next;
} AgentVaultCache;

static void agent_vault_cache_init(AgentVaultCache *c) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
    pthread_mutex_init(&c->mu, NULL);
    c->inited = true;
}

static void agent_vault_cache_clear(AgentVaultCache *c) {
    if (!c || !c->inited) return;
    pthread_mutex_destroy(&c->mu);
    memset(c, 0, sizeof(*c));
}

/* Compute lightweight directory content signature (dir mtime + entry count + max child mtime).
 * Only opens the directory when its own mtime changed or 10 s elapsed since last check. */
static uint64_t agent_dir_signature(const char *dir_path, size_t *file_count_out) {
    if (file_count_out) *file_count_out = 0u;
    if (!dir_path || !*dir_path) return 0u;
    struct stat dst;
    if (stat(dir_path, &dst) != 0 || !S_ISDIR(dst.st_mode)) return 0u;

    uint64_t sig = 14695981039346656037ULL;
    uint64_t dm = (uint64_t)dst.st_mtime * 1000000ULL + (uint64_t)dst.st_mtim.tv_nsec / 1000ULL;
    sig = (sig ^ dm) * 1099511628211ULL;

    GDir *d = g_dir_open(dir_path, 0, NULL);
    if (!d) return sig;
    size_t cnt = 0u;
    const char *ent = NULL;
    while ((ent = g_dir_read_name(d)) != NULL) {
        if (ent[0] == '.') continue;
        g_autofree char *full = g_build_filename(dir_path, ent, NULL);
        struct stat st;
        if (stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
            cnt++;
            uint64_t fm = (uint64_t)st.st_mtime * 1000000ULL + (uint64_t)st.st_size;
            sig ^= rosie_hash_fnv1a64(ent, strlen(ent)) ^ (fm * 1099511628211ULL);
        }
    }
    g_dir_close(d);
    if (file_count_out) *file_count_out = cnt;
    return sig;
}

static size_t agent_vault_cache_meeting_rag(AgentVaultCache *c,
                                            const char *vault_dir,
                                            const char *query,
                                            char *out,
                                            size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!c || !c->inited || !vault_dir || !*vault_dir || !query || !*query) return 0u;

    int64_t cur_mtime = rosie_fs_mtime_us(vault_dir);
    if (cur_mtime <= 0) return 0u; /* directory does not exist -> 0 disk walk */

    int64_t now = rosie_time_monotonic_us();
    uint64_t qhash = rosie_hash_fnv1a64(query, strlen(query));
    uint64_t dir_sig = 0u;
    size_t file_cnt = 0u;
    bool need_rescan = false;

    pthread_mutex_lock(&c->mu);
    if (strcmp(c->mtg_dir, vault_dir) != 0 ||
        c->mtg_dir_mtime_us != cur_mtime ||
        (now - c->mtg_stat_ts_us) > 10000000LL) {
        need_rescan = true;
    } else {
        dir_sig  = c->mtg_dir_sig;
        file_cnt = c->mtg_file_count;
    }
    pthread_mutex_unlock(&c->mu);

    if (need_rescan) {
        dir_sig = agent_dir_signature(vault_dir, &file_cnt);
        pthread_mutex_lock(&c->mu);
        rosie_strlcpy(c->mtg_dir, vault_dir, sizeof(c->mtg_dir));
        c->mtg_dir_mtime_us = cur_mtime;
        c->mtg_dir_sig      = dir_sig;
        c->mtg_file_count   = file_cnt;
        c->mtg_stat_ts_us   = now;
        pthread_mutex_unlock(&c->mu);
    }

    if (file_cnt == 0u) return 0u;

    pthread_mutex_lock(&c->mu);
    for (uint32_t i = 0u; i < AGENT_RAG_CACHE_SLOTS; i++) {
        if (c->mtg_ring[i].valid &&
            c->mtg_ring[i].query_hash == qhash &&
            c->mtg_ring[i].dir_sig == dir_sig) {
            rosie_strlcpy(out, c->mtg_ring[i].context, out_cap);
            pthread_mutex_unlock(&c->mu);
            return strlen(out);
        }
    }
    pthread_mutex_unlock(&c->mu);

    size_t n = rosie_meeting_build_vault_rag_context(vault_dir, query, out, out_cap);

    pthread_mutex_lock(&c->mu);
    uint32_t slot = c->mtg_ring_next++ % AGENT_RAG_CACHE_SLOTS;
    c->mtg_ring[slot].valid      = true;
    c->mtg_ring[slot].query_hash = qhash;
    c->mtg_ring[slot].dir_sig    = dir_sig;
    rosie_strlcpy(c->mtg_ring[slot].context, out, sizeof(c->mtg_ring[slot].context));
    pthread_mutex_unlock(&c->mu);
    return n;
}

static size_t agent_vault_cache_drop_rag(AgentVaultCache *c,
                                         const RosieAuthzCtx *authz,
                                         const uint8_t *enc_key_opt,
                                         const char *query,
                                         char *out,
                                         size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!c || !c->inited || !authz || authz->incognito || !authz->data_dir[0] || !query || !*query) {
        return 0u;
    }

    g_autofree char *priv_dir = g_build_filename(authz->data_dir, "files",
                                                 authz->identity_id[0] ? authz->identity_id : "sandbox",
                                                 NULL);
    g_autofree char *shared_dir = g_build_filename(authz->data_dir, "files", "everyone", NULL);
    int64_t pm = rosie_fs_mtime_us(priv_dir);
    int64_t sm = rosie_fs_mtime_us(shared_dir);
    if (pm <= 0 && sm <= 0) return 0u; /* neither vault folder exists -> 0 disk walk */

    int64_t now = rosie_time_monotonic_us();
    uint64_t qhash = rosie_hash_fnv1a64(query, strlen(query));
    uint64_t dir_sig = 0u;
    size_t file_cnt = 0u;
    bool need_rescan = false;

    pthread_mutex_lock(&c->mu);
    if (strcmp(c->drop_identity, authz->identity_id) != 0 ||
        c->drop_priv_mtime_us != pm ||
        c->drop_shared_mtime_us != sm ||
        (now - c->drop_stat_ts_us) > 10000000LL) {
        need_rescan = true;
    } else {
        dir_sig  = c->drop_dir_sig;
        file_cnt = c->drop_file_count;
    }
    pthread_mutex_unlock(&c->mu);

    if (need_rescan) {
        size_t pc = 0u, sc = 0u;
        uint64_t ps = (pm > 0) ? agent_dir_signature(priv_dir, &pc) : 0u;
        uint64_t ss = (sm > 0) ? agent_dir_signature(shared_dir, &sc) : 0u;
        dir_sig = ps ^ (ss * 1099511628211ULL) ^ (enc_key_opt ? 0x5A5A5A5AULL : 0ULL);
        file_cnt = pc + sc;
        pthread_mutex_lock(&c->mu);
        rosie_strlcpy(c->drop_identity, authz->identity_id, sizeof(c->drop_identity));
        c->drop_priv_mtime_us   = pm;
        c->drop_shared_mtime_us = sm;
        c->drop_dir_sig         = dir_sig;
        c->drop_file_count      = file_cnt;
        c->drop_stat_ts_us      = now;
        pthread_mutex_unlock(&c->mu);
    }

    if (file_cnt == 0u) return 0u;

    pthread_mutex_lock(&c->mu);
    for (uint32_t i = 0u; i < AGENT_RAG_CACHE_SLOTS; i++) {
        if (c->drop_ring[i].valid &&
            c->drop_ring[i].query_hash == qhash &&
            c->drop_ring[i].dir_sig == dir_sig &&
            strcmp(c->drop_ring[i].identity, authz->identity_id) == 0) {
            rosie_strlcpy(out, c->drop_ring[i].context, out_cap);
            pthread_mutex_unlock(&c->mu);
            return strlen(out);
        }
    }
    pthread_mutex_unlock(&c->mu);

    RosieRagHit vhits[4];
    memset(vhits, 0, sizeof(vhits));
    size_t vn = rosie_vault_rag_search(authz, NULL, enc_key_opt, query, vhits, 4u);
    size_t written = 0u;
    if (vn > 0u) {
        written = rosie_vault_rag_format_prompt(vhits, vn, out, out_cap);
    }

    pthread_mutex_lock(&c->mu);
    uint32_t slot = c->drop_ring_next++ % AGENT_RAG_CACHE_SLOTS;
    c->drop_ring[slot].valid      = true;
    c->drop_ring[slot].query_hash = qhash;
    c->drop_ring[slot].dir_sig    = dir_sig;
    rosie_strlcpy(c->drop_ring[slot].identity, authz->identity_id, sizeof(c->drop_ring[slot].identity));
    rosie_strlcpy(c->drop_ring[slot].context, out, sizeof(c->drop_ring[slot].context));
    pthread_mutex_unlock(&c->mu);
    return written;
}

/* ---------- 4. Dormant-Until-Configured Local IoT Hub Runtime (H-20) ---------- */

typedef struct {
    bool              configured;
    char              cfg_path[512];
    int64_t           cfg_mtime_us;
    char              mqtt_host[128];
    int               mqtt_port;
    char              mqtt_user[64];
    char              mqtt_pass[128];
    char              ha_url[256];
    char              ha_token[256];
    RosieIotTransport transport;
} AgentIotRuntime;

static bool agent_iot_is_safe_ident(const char *s) {
    if (!s || !*s) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.')) {
            return false;
        }
    }
    return true;
}

static bool agent_iot_mqtt_send_all(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0u;
    while (off < len) {
        ssize_t nw = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (nw > 0) off += (size_t)nw;
        else if (nw < 0 && errno == EINTR) continue;
        else return false;
    }
    return true;
}

/* On-demand zero-thread MQTT 3.1.1 publish: opens TCP socket only when executing a command. */
static bool agent_iot_mqtt_publish(void *ctx, const char *topic, const char *payload, bool retain) {
    AgentIotRuntime *rt = (AgentIotRuntime *)ctx;
    if (!rt || !rt->configured || !rt->mqtt_host[0] || !topic || !*topic) return false;
    int port = (rt->mqtt_port > 0 && rt->mqtt_port <= 65535) ? rt->mqtt_port : 1883;

    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(rt->mqtt_host, port_s, &hints, &res) != 0 || !res) return false;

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

    uint8_t pkt[1024];
    bool ok = false;
    size_t clen = rosie_mqtt_encode_connect(
        "rosie-desktop",
        rt->mqtt_user[0] ? rt->mqtt_user : NULL,
        rt->mqtt_pass[0] ? rt->mqtt_pass : NULL,
        15u, pkt, sizeof(pkt));
    if (clen > 0u && agent_iot_mqtt_send_all(fd, pkt, clen)) {
        uint8_t rx[16];
        ssize_t nr = recv(fd, rx, sizeof(rx), 0);
        RosieMqttPacket ack;
        if (nr > 0 && rosie_mqtt_decode(rx, (size_t)nr, &ack) == 1 &&
            ack.packet_type == ROSIE_MQTT_CONNACK && ack.connack_rc == 0u) {
            const uint8_t *pl = (const uint8_t *)(payload ? payload : "");
            size_t plen = rosie_mqtt_encode_publish(topic, pl, strlen((const char *)pl),
                                                    retain, pkt, sizeof(pkt));
            if (plen > 0u && agent_iot_mqtt_send_all(fd, pkt, plen)) {
                ok = true;
            }
            size_t dlen = rosie_mqtt_encode_disconnect(pkt, sizeof(pkt));
            if (dlen > 0u) (void)agent_iot_mqtt_send_all(fd, pkt, dlen);
        }
    }
    close(fd);
    return ok;
}

/* On-demand zero-thread Home Assistant service call via stdin-authenticated curl. */
static bool agent_iot_ha_call_service(void *ctx,
                                      const char *domain,
                                      const char *service,
                                      const char *entity_id,
                                      const char *data_json) {
    AgentIotRuntime *rt = (AgentIotRuntime *)ctx;
    if (!rt || !rt->configured || !rt->ha_url[0]) return false;
    if (!rosie_str_starts_with(rt->ha_url, "http://") &&
        !rosie_str_starts_with(rt->ha_url, "https://")) {
        return false;
    }
    if (!agent_iot_is_safe_ident(domain) || !agent_iot_is_safe_ident(service)) return false;
    if (entity_id && *entity_id && !agent_iot_is_safe_ident(entity_id)) return false;

    size_t ulen = strlen(rt->ha_url);
    while (ulen > 0u && rt->ha_url[ulen - 1u] == '/') ulen--;
    char endpoint[384];
    snprintf(endpoint, sizeof(endpoint), "%.*s/api/services/%s/%s",
             (int)ulen, rt->ha_url, domain, service);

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

    char cfg_stdin[512] = "";
    if (rt->ha_token[0]) {
        size_t pos = 0u;
        const char *pfx = "header = \"Authorization: Bearer ";
        size_t plen = strlen(pfx);
        memcpy(cfg_stdin, pfx, plen);
        pos = plen;
        for (size_t i = 0u; rt->ha_token[i] && pos + 3u < sizeof(cfg_stdin); i++) {
            unsigned char c = (unsigned char)rt->ha_token[i];
            if (c < 0x20u || c == 0x7fu) continue;
            if (c == '"' || c == '\\') cfg_stdin[pos++] = '\\';
            cfg_stdin[pos++] = (char)c;
        }
        cfg_stdin[pos++] = '"';
        cfg_stdin[pos++] = '\n';
        cfg_stdin[pos]   = '\0';
    }

    int rc = -1;
    const char *bstr = body.data ? body.data : "{}";
    g_autofree char *resp = NULL;
    if (cfg_stdin[0]) {
        const char *argv[] = {
            "curl", "-sS", "-f", "--max-time", "5", "--config", "-",
            "-H", "Content-Type: application/json",
            "-d", bstr, endpoint, NULL
        };
        resp = agent_spawn_curl_with_stdin_config(argv, cfg_stdin, &rc);
        rosie_secure_zero(cfg_stdin, sizeof(cfg_stdin));
    } else {
        const char *argv[] = {
            "curl", "-sS", "-f", "--max-time", "5",
            "-H", "Content-Type: application/json",
            "-d", bstr, endpoint, NULL
        };
        resp = agent_spawn_capture_stdout_ex(argv, false, &rc);
    }
    rosie_str_clear(&body);
    return rc == 0;
}

static RosieIotDevKind agent_iot_parse_kind(const char *s) {
    if (!s || !*s) return ROSIE_IOT_DEV_SWITCH;
    if (rosie_str_ieq(s, "light"))   return ROSIE_IOT_DEV_LIGHT;
    if (rosie_str_ieq(s, "climate") || rosie_str_ieq(s, "thermostat")) return ROSIE_IOT_DEV_CLIMATE;
    if (rosie_str_ieq(s, "media"))   return ROSIE_IOT_DEV_MEDIA;
    if (rosie_str_ieq(s, "lock"))    return ROSIE_IOT_DEV_LOCK;
    if (rosie_str_ieq(s, "alarm"))   return ROSIE_IOT_DEV_ALARM;
    if (rosie_str_ieq(s, "sensor"))  return ROSIE_IOT_DEV_SENSOR;
    return ROSIE_IOT_DEV_SWITCH;
}

static const char *agent_iot_kind_name(RosieIotDevKind kind) {
    switch (kind) {
    case ROSIE_IOT_DEV_LIGHT:   return "light";
    case ROSIE_IOT_DEV_SWITCH:  return "switch";
    case ROSIE_IOT_DEV_CLIMATE: return "climate";
    case ROSIE_IOT_DEV_MEDIA:   return "media";
    case ROSIE_IOT_DEV_LOCK:    return "lock";
    case ROSIE_IOT_DEV_ALARM:   return "alarm";
    case ROSIE_IOT_DEV_SENSOR:  return "sensor";
    default:                    return "switch";
    }
}

static void agent_iot_clear(AgentIotRuntime *rt) {
    if (!rt) return;
    rosie_secure_zero(rt->mqtt_pass, sizeof(rt->mqtt_pass));
    rosie_secure_zero(rt->ha_token, sizeof(rt->ha_token));
    memset(rt, 0, sizeof(*rt));
}

static bool agent_iot_resolve_config_path(char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const char *xdg = g_getenv("XDG_CONFIG_HOME");
    const char *home = g_get_home_dir();
    g_autofree char *cfg_path = (xdg && *xdg)
        ? g_build_filename(xdg, "rosie", "iot.json", NULL)
        : (home && *home ? g_build_filename(home, ".config", "rosie", "iot.json", NULL) : NULL);
    if (!cfg_path || !*cfg_path) return false;
    rosie_strlcpy(out, cfg_path, cap);
    return true;
}

/* Load optional `~/.config/rosie/iot.json` from `cfg_path` (caller cleared `rt` and set path/mtime).
 * Remains 100% dormant (0 threads, 0 sockets) if missing or `"enabled"` is false. */
static void agent_iot_load_from_path(RosieIotHub *hub, AgentIotRuntime *rt, const char *cfg_path) {
    if (!hub || !rt) return;
    rosie_iot_init(hub, NULL, NULL);
    if (!cfg_path || !*cfg_path || !g_file_test(cfg_path, G_FILE_TEST_IS_REGULAR)) return;

    size_t len = 0u;
    char *raw = rosie_fs_read_file(cfg_path, &len);
    if (!raw || len == 0u) { free(raw); return; }

    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, raw, (gssize)len, NULL)) {
        free(raw);
        return;
    }
    free(raw);
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return;
    JsonObject *obj = json_node_get_object(root);

    bool enabled = true;
    if (json_object_has_member(obj, "enabled")) {
        enabled = json_object_get_boolean_member(obj, "enabled") == TRUE;
    }
    if (!enabled) return;

    if (json_object_has_member(obj, "mqtt_host")) {
        const char *v = json_object_get_string_member(obj, "mqtt_host");
        if (v) rosie_strlcpy(rt->mqtt_host, v, sizeof(rt->mqtt_host));
    }
    if (json_object_has_member(obj, "mqtt_port")) {
        rt->mqtt_port = (int)json_object_get_int_member(obj, "mqtt_port");
    }
    if (json_object_has_member(obj, "mqtt_user")) {
        const char *v = json_object_get_string_member(obj, "mqtt_user");
        if (v) rosie_strlcpy(rt->mqtt_user, v, sizeof(rt->mqtt_user));
    }
    if (json_object_has_member(obj, "mqtt_pass")) {
        const char *v = json_object_get_string_member(obj, "mqtt_pass");
        if (v) rosie_strlcpy(rt->mqtt_pass, v, sizeof(rt->mqtt_pass));
    }
    if (json_object_has_member(obj, "ha_url")) {
        const char *v = json_object_get_string_member(obj, "ha_url");
        if (v) rosie_strlcpy(rt->ha_url, v, sizeof(rt->ha_url));
    }
    if (json_object_has_member(obj, "ha_token")) {
        const char *v = json_object_get_string_member(obj, "ha_token");
        if (v) rosie_strlcpy(rt->ha_token, v, sizeof(rt->ha_token));
    }
    if (!rt->mqtt_host[0] && !rt->ha_url[0]) return;

    rt->configured                = true;
    rt->transport.name            = "linux-ondemand-iot";
    rt->transport.ctx             = rt;
    rt->transport.mqtt_publish    = rt->mqtt_host[0] ? agent_iot_mqtt_publish : NULL;
    rt->transport.ha_call_service = rt->ha_url[0] ? agent_iot_ha_call_service : NULL;
    rosie_iot_init(hub, &rt->transport, rt);

    if (json_object_has_member(obj, "devices")) {
        JsonArray *devs = json_object_get_array_member(obj, "devices");
        guint n = devs ? json_array_get_length(devs) : 0u;
        for (guint i = 0u; i < n && i < 64u; i++) {
            JsonObject *d = json_array_get_object_element(devs, i);
            if (!d) continue;
            RosieIotDevice dev;
            memset(&dev, 0, sizeof(dev));
            if (json_object_has_member(d, "id")) {
                const char *v = json_object_get_string_member(d, "id");
                if (v) rosie_strlcpy(dev.id, v, sizeof(dev.id));
            }
            if (json_object_has_member(d, "name")) {
                const char *v = json_object_get_string_member(d, "name");
                if (v) rosie_strlcpy(dev.name, v, sizeof(dev.name));
            }
            if (json_object_has_member(d, "room")) {
                const char *v = json_object_get_string_member(d, "room");
                if (v) rosie_strlcpy(dev.room, v, sizeof(dev.room));
            }
            if (json_object_has_member(d, "mqtt_cmd_topic")) {
                const char *v = json_object_get_string_member(d, "mqtt_cmd_topic");
                if (v) rosie_strlcpy(dev.mqtt_cmd_topic, v, sizeof(dev.mqtt_cmd_topic));
            }
            if (json_object_has_member(d, "ha_entity_id")) {
                const char *v = json_object_get_string_member(d, "ha_entity_id");
                if (v) rosie_strlcpy(dev.ha_entity_id, v, sizeof(dev.ha_entity_id));
            }
            if (json_object_has_member(d, "kind")) {
                dev.kind = agent_iot_parse_kind(json_object_get_string_member(d, "kind"));
            }
            if (dev.id[0] || dev.name[0]) {
                if (!dev.id[0]) rosie_strlcpy(dev.id, dev.name, sizeof(dev.id));
                if (!dev.name[0]) rosie_strlcpy(dev.name, dev.id, sizeof(dev.name));
                (void)rosie_iot_register_device(hub, &dev);
            }
        }
    }
    fprintf(stderr, "rosie-iot: armed on-demand local hub (%zu device(s), mqtt=%d, ha=%d)\n",
            hub->count, rt->mqtt_host[0] ? 1 : 0, rt->ha_url[0] ? 1 : 0);
}

/* Hot-reload `~/.config/rosie/iot.json` via lightweight O(1) stat mtime check.
 * Returns true if the IoT config was reloaded (or transitioned to dormant). */
static bool agent_iot_reload_if_changed(RosieIotHub *hub, AgentIotRuntime *rt) {
    if (!hub || !rt) return false;
    char path[512] = "";
    if (!agent_iot_resolve_config_path(path, sizeof(path))) return false;
    int64_t cur_mt = rosie_fs_mtime_us(path);
    if (rt->cfg_path[0] && strcmp(rt->cfg_path, path) == 0 && rt->cfg_mtime_us == cur_mt) {
        return false;
    }
    agent_iot_clear(rt);
    rosie_strlcpy(rt->cfg_path, path, sizeof(rt->cfg_path));
    rt->cfg_mtime_us = cur_mt;
    if (cur_mt > 0) {
        agent_iot_load_from_path(hub, rt, path);
    } else {
        rosie_iot_init(hub, NULL, NULL);
    }
    return true;
}

/* Initial load of optional `~/.config/rosie/iot.json`. Remains 100% dormant if missing/disabled. */
static void agent_iot_load_if_configured(RosieIotHub *hub, AgentIotRuntime *rt) {
    if (!hub || !rt) return;
    agent_iot_clear(rt);
    rosie_iot_init(hub, NULL, NULL);
    (void)agent_iot_reload_if_changed(hub, rt);
}

#endif /* ROSIE_CU_AGENT_PRIVACY_ENV_H */
