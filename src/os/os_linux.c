/* Native Linux Platform Implementation of `RosieOsServices` (Block 8).
 *
 * Uses zero custom daemons / zero busy loops:
 *   - Timers       : Linux kernel `timerfd_create(CLOCK_MONOTONIC)` + `epoll`
 *   - Scheduling   : `systemd --user` timers (survives reboots)
 *   - Notifications: Session D-Bus `org.freedesktop.Notifications` (with action buttons!)
 *   - Sleep Inhibit: System D-Bus `org.freedesktop.login1.Manager.Inhibit`
 */
#define _GNU_SOURCE
#include "core/rosie_os_services.h"
#include "core/rosie_workflow.h"

#include <ctype.h>
#include <gio/gio.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_LINUX_TIMERS 32
#define MAX_INHIBITORS   8

typedef struct {
    RosieTimerId id;
    uint32_t     gen;
    int          tfd;
    RosieTimerCb cb;
    void        *user;
    bool         periodic;
    bool         active;
} LinuxTimerSlot;

static pthread_mutex_t g_tm_mu = PTHREAD_MUTEX_INITIALIZER;
static LinuxTimerSlot  g_timers[MAX_LINUX_TIMERS];
static int             g_epfd = -1;
static pthread_t       g_tm_thread;
static bool            g_tm_started = false;
static atomic_bool     g_tm_stop = false;
static RosieTimerId    g_next_tid = 1u;
static uint32_t        g_next_gen = 1u;

static int             g_inhibit_fds[MAX_INHIBITORS];
static uint32_t        g_inhibit_cookies[MAX_INHIBITORS];
static uint32_t        g_next_cookie = 1u;

static void *timer_epoll_loop(void *arg) {
    (void)arg;
    struct epoll_event evs[16];
    while (!atomic_load(&g_tm_stop)) {
        int n = epoll_wait(g_epfd, evs, 16, 250);
        if (n <= 0) continue;
        for (int i = 0; i < n; i++) {
            /* epoll tag = (generation << 32) | slot: never trust a raw (possibly reused) FD number. */
            uint64_t tag  = evs[i].data.u64;
            uint32_t slot = (uint32_t)(tag & 0xFFFFFFFFu);
            uint32_t gen  = (uint32_t)(tag >> 32);

            RosieTimerCb cb = NULL;
            void *user = NULL;
            RosieTimerId tid = 0;

            /* Lock g_tm_mu BEFORE touching tfd so linux_timer_cancel() cannot close/reuse it. */
            pthread_mutex_lock(&g_tm_mu);
            if (slot < MAX_LINUX_TIMERS && g_timers[slot].active &&
                g_timers[slot].gen == gen && g_timers[slot].tfd >= 0) {
                int fd = g_timers[slot].tfd;
                uint64_t expirations = 0;
                ssize_t rd = read(fd, &expirations, sizeof(expirations));
                if (rd == (ssize_t)sizeof(expirations)) {
                    cb   = g_timers[slot].cb;
                    user = g_timers[slot].user;
                    tid  = g_timers[slot].id;
                    if (!g_timers[slot].periodic) {
                        epoll_ctl(g_epfd, EPOLL_CTL_DEL, fd, NULL);
                        close(fd);
                        g_timers[slot].tfd = -1;
                        g_timers[slot].active = false;
                        g_timers[slot].gen++;
                    }
                }
            }
            pthread_mutex_unlock(&g_tm_mu);

            if (cb) cb(tid, user);
        }
    }
    return NULL;
}

static void ensure_timer_loop(void) {
    if (g_tm_started) return;
    g_epfd = epoll_create1(EPOLL_CLOEXEC);
    if (g_epfd < 0) return;
    atomic_store(&g_tm_stop, false);
    if (pthread_create(&g_tm_thread, NULL, timer_epoll_loop, NULL) == 0) {
        g_tm_started = true;
    } else {
        close(g_epfd);
        g_epfd = -1;
    }
}

static RosieTimerId linux_timer_arm(uint32_t delay_ms, uint32_t interval_ms,
                                    RosieTimerCb cb, void *user) {
    if (!cb) return 0u;
    pthread_mutex_lock(&g_tm_mu);
    ensure_timer_loop();
    if (!g_tm_started) {
        pthread_mutex_unlock(&g_tm_mu);
        return 0u;
    }

    int slot = -1;
    for (int i = 0; i < MAX_LINUX_TIMERS; i++) {
        if (!g_timers[i].active) { slot = i; break; }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&g_tm_mu);
        return 0u;
    }

    int tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (tfd < 0) {
        pthread_mutex_unlock(&g_tm_mu);
        return 0u;
    }

    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    uint32_t d = delay_ms > 0u ? delay_ms : 1u;
    its.it_value.tv_sec  = (time_t)(d / 1000u);
    its.it_value.tv_nsec = (long)((d % 1000u) * 1000000u);
    if (interval_ms > 0u) {
        its.it_interval.tv_sec  = (time_t)(interval_ms / 1000u);
        its.it_interval.tv_nsec = (long)((interval_ms % 1000u) * 1000000u);
    }

    if (timerfd_settime(tfd, 0, &its, NULL) < 0) {
        close(tfd);
        pthread_mutex_unlock(&g_tm_mu);
        return 0u;
    }

    uint32_t gen = g_next_gen++;
    if (gen == 0u) gen = g_next_gen++;

    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.u64 = ((uint64_t)gen << 32) | (uint64_t)(uint32_t)slot;
    if (epoll_ctl(g_epfd, EPOLL_CTL_ADD, tfd, &ev) < 0) {
        close(tfd);
        pthread_mutex_unlock(&g_tm_mu);
        return 0u;
    }

    RosieTimerId tid = g_next_tid++;
    g_timers[slot].id = tid;
    g_timers[slot].gen = gen;
    g_timers[slot].tfd = tfd;
    g_timers[slot].cb = cb;
    g_timers[slot].user = user;
    g_timers[slot].periodic = (interval_ms > 0u);
    g_timers[slot].active = true;

    pthread_mutex_unlock(&g_tm_mu);
    return tid;
}

static void linux_timer_cancel(RosieTimerId id) {
    if (id == 0u) return;
    pthread_mutex_lock(&g_tm_mu);
    for (int i = 0; i < MAX_LINUX_TIMERS; i++) {
        if (g_timers[i].active && g_timers[i].id == id) {
            if (g_epfd >= 0 && g_timers[i].tfd >= 0) {
                epoll_ctl(g_epfd, EPOLL_CTL_DEL, g_timers[i].tfd, NULL);
            }
            if (g_timers[i].tfd >= 0) close(g_timers[i].tfd);
            g_timers[i].tfd = -1;
            g_timers[i].active = false;
            g_timers[i].gen++;
            break;
        }
    }
    pthread_mutex_unlock(&g_tm_mu);
}

static bool sched_job_id_valid(const char *job_id) {
    if (!job_id || !*job_id) return false;
    size_t len = strlen(job_id);
    if (len > 64u || job_id[0] == '-' || job_id[0] == '.') return false;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)job_id[i];
        if (!(isalnum(c) || c == '.' || c == '_' || c == '-')) return false;
        if (c == '.' && i + 1u < len && job_id[i + 1u] == '.') return false;
    }
    return true;
}

/* Reject shell interpreters / privilege escalation / generic exec wrappers as scheduled argv[0]. */
static bool sched_exe_is_forbidden(const char *exe) {
    if (!exe || !*exe) return true;
    const char *base = strrchr(exe, '/');
    base = base ? (base + 1) : exe;
    static const char *const k_deny[] = {
        "sh", "bash", "zsh", "dash", "fish", "ksh", "mksh", "csh", "tcsh", "ash", "busybox",
        "sudo", "su", "doas", "pkexec", "run0", "env", "eval", "exec", "xargs", "nohup",
        "setsid", "python", "python3", "perl", "ruby", "node", "php", "lua", "awk", "gawk",
        "curl", "wget", "nc", "ncat", "socat", "systemd-run", "systemctl", "rm", "dd", "mkfs"
    };
    for (size_t i = 0u; i < sizeof(k_deny) / sizeof(k_deny[0]); i++) {
        if (g_ascii_strcasecmp(base, k_deny[i]) == 0) return true;
    }
    if (g_ascii_strncasecmp(base, "python", 6) == 0 || g_ascii_strncasecmp(base, "mkfs.", 5) == 0) return true;
    return false;
}

/* Tokenize `command` into a literal argv[] (NO /bin/sh -c), rejecting all shell metacharacters. */
static int sched_tokenize_argv(const char *command, char tok_bufs[24][256], const char *argv_out[25]) {
    if (!command || !*command) return -1;
    for (const char *c = command; *c; c++) {
        unsigned char uc = (unsigned char)*c;
        if (*c == '|' || *c == ';' || *c == '&' || *c == '>' || *c == '<' || *c == '`' ||
            *c == '$' || *c == '(' || *c == ')' || *c == '{' || *c == '}' || *c == '*' ||
            *c == '?' || *c == '[' || *c == ']' || *c == '~' || *c == '\\' || *c == '!' ||
            (uc < 0x20u && *c != '\t') || uc == 0x7Fu) {
            return -1;
        }
    }
    int argc = 0;
    const char *p = command;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        if (argc >= 24) return -1;
        size_t o = 0u;
        char quote = 0;
        while (*p) {
            if (quote) {
                if (*p == quote) { quote = 0; p++; continue; }
            } else {
                if (isspace((unsigned char)*p)) break;
                if (*p == '\'' || *p == '"') { quote = *p++; continue; }
            }
            if (o + 1u >= 256u) return -1;
            tok_bufs[argc][o++] = *p++;
        }
        if (quote != 0) return -1;
        tok_bufs[argc][o] = '\0';
        argv_out[argc] = tok_bufs[argc];
        argc++;
    }
    argv_out[argc] = NULL;
    return argc;
}

/* Persistent/transient scheduling via `systemd --user` timers (synchronous exit verification). */
static bool linux_schedule_remove(const char *job_id) {
    if (!sched_job_id_valid(job_id)) return false;
    char unit[144];
    snprintf(unit, sizeof(unit), "rosie-job-%s.timer", job_id);
    const char *argv[] = { "systemctl", "--user", "stop", unit, NULL };
    gint status = 0;
    GError *err = NULL;
    gboolean ok = g_spawn_sync(NULL, (char **)argv, NULL,
                               G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                               G_SPAWN_STDERR_TO_DEV_NULL,
                               NULL, NULL, NULL, NULL, &status, &err);
    if (err) g_error_free(err);
    return ok == TRUE && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool linux_schedule_add(const char *job_id, const char *spec, const char *command) {
    if (!sched_job_id_valid(job_id) || !spec || !*spec || !command || !*command) return false;
    char norm[128];
    if (!rosie_workflow_normalize_schedule(spec, norm, sizeof(norm))) return false;

    /* Direct tokenized argv — never `/bin/sh -c <untrusted>`. */
    char tok_bufs[24][256];
    const char *cmd_argv[25];
    int cmd_argc = sched_tokenize_argv(command, tok_bufs, cmd_argv);
    if (cmd_argc <= 0 || sched_exe_is_forbidden(cmd_argv[0])) return false;

    /* Replace any existing timer for this job_id cleanly so re-scheduling is idempotent */
    (void)linux_schedule_remove(job_id);

    char unit[128];
    snprintf(unit, sizeof(unit), "rosie-job-%s", job_id);
    const char *argv[40];
    int ac = 0;
    argv[ac++] = "systemd-run";
    argv[ac++] = "--user";
    argv[ac++] = "--unit";
    argv[ac++] = unit;
    argv[ac++] = "--on-calendar";
    argv[ac++] = norm;
    argv[ac++] = "--";
    for (int i = 0; i < cmd_argc && ac < 39; i++) argv[ac++] = cmd_argv[i];
    argv[ac] = NULL;
    gint status = 0;
    GError *err = NULL;
    gboolean ok = g_spawn_sync(NULL, (char **)argv, NULL,
                               G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                               G_SPAWN_STDERR_TO_DEV_NULL,
                               NULL, NULL, NULL, NULL, &status, &err);
    if (err) g_error_free(err);
    return ok == TRUE && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* Native D-Bus `org.freedesktop.Notifications` with clickable action buttons! */
typedef struct {
    uint32_t            notif_id;
    RosieNotifyActionCb cb;
    void               *user;
    guint               sig_sub;
    guint               closed_sub;
    GDBusConnection    *conn;
} NotifyHook;

static void notify_hook_free(NotifyHook *h) {
    if (!h) return;
    if (h->conn) {
        if (h->sig_sub)    g_dbus_connection_signal_unsubscribe(h->conn, h->sig_sub);
        if (h->closed_sub) g_dbus_connection_signal_unsubscribe(h->conn, h->closed_sub);
        g_object_unref(h->conn);
    }
    h->sig_sub = 0u;
    h->closed_sub = 0u;
    h->conn = NULL;
    free(h);
}

static void on_dbus_action_invoked(GDBusConnection *conn, const gchar *sender,
                                   const gchar *path, const gchar *iface,
                                   const gchar *signal_name, GVariant *params,
                                   gpointer userdata) {
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal_name;
    NotifyHook *h = (NotifyHook *)userdata;
    if (!h || !params || !g_variant_is_of_type(params, G_VARIANT_TYPE("(us)"))) return;
    guint32 nid = 0;
    const gchar *act = NULL;
    g_variant_get(params, "(u&s)", &nid, &act);
    if (nid == h->notif_id) {
        RosieNotifyActionCb cb = h->cb;
        void *user = h->user;
        char act_copy[128];
        g_strlcpy(act_copy, act ? act : "", sizeof(act_copy));
        notify_hook_free(h);
        if (cb) cb(nid, act_copy, user);
    }
}

/* Free NotifyHook + GDBusConnection ref when notification is dismissed/expired/closed. */
static void on_dbus_notification_closed(GDBusConnection *conn, const gchar *sender,
                                        const gchar *path, const gchar *iface,
                                        const gchar *signal_name, GVariant *params,
                                        gpointer userdata) {
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal_name;
    NotifyHook *h = (NotifyHook *)userdata;
    if (!h || !params || !g_variant_is_of_type(params, G_VARIANT_TYPE("(uu)"))) return;
    guint32 nid = 0, reason = 0;
    g_variant_get(params, "(uu)", &nid, &reason);
    (void)reason;
    if (nid == h->notif_id) notify_hook_free(h);
}

static uint32_t linux_notify_send(const char *title, const char *body,
                                  RosieNotifyUrgency urgency,
                                  const RosieNotifyAction *actions, size_t n_actions,
                                  RosieNotifyActionCb cb, void *user) {
    GError *err = NULL;
    GDBusConnection *conn = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!conn) {
        if (err) g_error_free(err);
        return 0u;
    }

    GVariantBuilder act_b;
    g_variant_builder_init(&act_b, G_VARIANT_TYPE("as"));
    for (size_t i = 0; i < n_actions && actions; i++) {
        if (actions[i].id && actions[i].label) {
            g_variant_builder_add(&act_b, "s", actions[i].id);
            g_variant_builder_add(&act_b, "s", actions[i].label);
        }
    }

    GVariantBuilder hints_b;
    g_variant_builder_init(&hints_b, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&hints_b, "{sv}", "urgency", g_variant_new_byte((guchar)urgency));

    GVariant *res = g_dbus_connection_call_sync(
        conn,
        "org.freedesktop.Notifications",
        "/org/freedesktop/Notifications",
        "org.freedesktop.Notifications",
        "Notify",
        g_variant_new("(susssasa{sv}i)",
                      "Rosie", (guint32)0, "rosie",
                      title ? title : "Rosie",
                      body ? body : "",
                      &act_b, &hints_b, (gint32)-1),
        G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE, 1500, NULL, &err);
    if (err) g_error_free(err);

    guint32 nid = 0u;
    if (res) {
        g_variant_get(res, "(u)", &nid);
        g_variant_unref(res);
    }

    if (nid > 0u && cb && n_actions > 0u) {
        NotifyHook *h = (NotifyHook *)calloc(1u, sizeof(*h));
        if (h) {
            h->notif_id = nid;
            h->cb = cb;
            h->user = user;
            h->conn = g_object_ref(conn);
            h->sig_sub = g_dbus_connection_signal_subscribe(
                conn, "org.freedesktop.Notifications",
                "org.freedesktop.Notifications", "ActionInvoked",
                "/org/freedesktop/Notifications", NULL,
                G_DBUS_SIGNAL_FLAGS_NONE, on_dbus_action_invoked, h, NULL);
            h->closed_sub = g_dbus_connection_signal_subscribe(
                conn, "org.freedesktop.Notifications",
                "org.freedesktop.Notifications", "NotificationClosed",
                "/org/freedesktop/Notifications", NULL,
                G_DBUS_SIGNAL_FLAGS_NONE, on_dbus_notification_closed, h, NULL);
            if (!h->sig_sub) notify_hook_free(h);
        }
    }

    g_object_unref(conn);
    return (uint32_t)nid;
}

static void linux_notify_close(uint32_t notif_id) {
    if (notif_id == 0u) return;
    GDBusConnection *conn = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!conn) return;
    GVariant *res = g_dbus_connection_call_sync(
        conn, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
        "org.freedesktop.Notifications", "CloseNotification",
        g_variant_new("(u)", (guint32)notif_id), NULL, G_DBUS_CALL_FLAGS_NONE, 500, NULL, NULL);
    if (res) g_variant_unref(res);
    g_object_unref(conn);
}

static uint32_t linux_inhibit_acquire(const char *reason) {
    GError *err = NULL;
    GDBusConnection *conn = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
    if (!conn) {
        if (err) g_error_free(err);
        return 0u;
    }
    GUnixFDList *fd_list = NULL;
    GVariant *res = g_dbus_connection_call_with_unix_fd_list_sync(
        conn, "org.freedesktop.login1", "/org/freedesktop/login1",
        "org.freedesktop.login1.Manager", "Inhibit",
        g_variant_new("(ssss)", "sleep:idle", "Rosie",
                      reason ? reason : "Active Rosie workflow", "block"),
        G_VARIANT_TYPE("(h)"), G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &fd_list, NULL, &err);
    if (err) g_error_free(err);
    uint32_t cookie = 0u;
    if (res && fd_list) {
        gint32 idx = 0;
        g_variant_get(res, "(h)", &idx);
        int fd = g_unix_fd_list_get(fd_list, idx, NULL);
        if (fd >= 0) {
            pthread_mutex_lock(&g_tm_mu);
            for (int i = 0; i < MAX_INHIBITORS; i++) {
                if (g_inhibit_cookies[i] == 0u) {
                    g_inhibit_fds[i] = fd;
                    cookie = g_next_cookie++;
                    g_inhibit_cookies[i] = cookie;
                    fd = -1;
                    break;
                }
            }
            pthread_mutex_unlock(&g_tm_mu);
            if (fd >= 0) close(fd);
        }
    }
    if (res) g_variant_unref(res);
    if (fd_list) g_object_unref(fd_list);
    g_object_unref(conn);
    return cookie;
}

static void linux_inhibit_release(uint32_t cookie) {
    if (cookie == 0u) return;
    pthread_mutex_lock(&g_tm_mu);
    for (int i = 0; i < MAX_INHIBITORS; i++) {
        if (g_inhibit_cookies[i] == cookie) {
            if (g_inhibit_fds[i] >= 0) close(g_inhibit_fds[i]);
            g_inhibit_fds[i] = -1;
            g_inhibit_cookies[i] = 0u;
            break;
        }
    }
    pthread_mutex_unlock(&g_tm_mu);
}

static uint64_t linux_user_idle_ms(void) {
    return 0u;
}

static bool linux_sub_win_events(RosieWinEventCb cb, void *user) {
    (void)cb; (void)user;
    return true;
}

static void linux_unsub_win_events(void) {}

static const RosieOsServices k_linux_os = {
    .name = "linux-native-systemd-dbus-timerfd",
    .monotonic_us = rosie_cu_monotonic_us,
    .timer_arm = linux_timer_arm,
    .timer_cancel = linux_timer_cancel,
    .schedule_add = linux_schedule_add,
    .schedule_remove = linux_schedule_remove,
    .notify_send = linux_notify_send,
    .notify_close = linux_notify_close,
    .inhibit_sleep_acquire = linux_inhibit_acquire,
    .inhibit_sleep_release = linux_inhibit_release,
    .user_idle_ms = linux_user_idle_ms,
    .subscribe_window_events = linux_sub_win_events,
    .unsubscribe_window_events = linux_unsub_win_events,
};

const RosieOsServices *rosie_os_services(void) {
    return &k_linux_os;
}
