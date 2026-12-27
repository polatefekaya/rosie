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
            int fd = evs[i].data.fd;
            uint64_t expirations = 0;
            ssize_t rd = read(fd, &expirations, sizeof(expirations));
            (void)rd;

            RosieTimerCb cb = NULL;
            void *user = NULL;
            RosieTimerId tid = 0;

            pthread_mutex_lock(&g_tm_mu);
            for (int s = 0; s < MAX_LINUX_TIMERS; s++) {
                if (g_timers[s].active && g_timers[s].tfd == fd) {
                    cb = g_timers[s].cb;
                    user = g_timers[s].user;
                    tid = g_timers[s].id;
                    if (!g_timers[s].periodic) {
                        epoll_ctl(g_epfd, EPOLL_CTL_DEL, fd, NULL);
                        close(fd);
                        g_timers[s].tfd = -1;
                        g_timers[s].active = false;
                    }
                    break;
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

    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.fd = tfd;
    if (epoll_ctl(g_epfd, EPOLL_CTL_ADD, tfd, &ev) < 0) {
        close(tfd);
        pthread_mutex_unlock(&g_tm_mu);
        return 0u;
    }

    RosieTimerId tid = g_next_tid++;
    g_timers[slot].id = tid;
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
            break;
        }
    }
    pthread_mutex_unlock(&g_tm_mu);
}

/* Persistent/transient scheduling via `systemd --user` timers (synchronous exit verification). */
static bool linux_schedule_remove(const char *job_id) {
    if (!job_id || !*job_id) return false;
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
    if (!job_id || !*job_id || !spec || !*spec || !command || !*command) return false;
    char norm[128];
    if (!rosie_workflow_normalize_schedule(spec, norm, sizeof(norm))) return false;

    /* Replace any existing timer for this job_id cleanly so re-scheduling is idempotent */
    (void)linux_schedule_remove(job_id);

    char unit[128];
    snprintf(unit, sizeof(unit), "rosie-job-%s", job_id);
    const char *argv[] = {
        "systemd-run", "--user", "--unit", unit, "--on-calendar", norm,
        "/bin/sh", "-c", command, NULL
    };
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
    GDBusConnection    *conn;
} NotifyHook;

static void on_dbus_action_invoked(GDBusConnection *conn, const gchar *sender,
                                   const gchar *path, const gchar *iface,
                                   const gchar *signal_name, GVariant *params,
                                   gpointer userdata) {
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal_name;
    NotifyHook *h = (NotifyHook *)userdata;
    if (!h || !params) return;
    guint32 nid = 0;
    const gchar *act = NULL;
    g_variant_get(params, "(u&s)", &nid, &act);
    if (nid == h->notif_id && h->cb) {
        h->cb(nid, act ? act : "", h->user);
        if (h->sig_sub && h->conn) {
            g_dbus_connection_signal_unsubscribe(h->conn, h->sig_sub);
            g_object_unref(h->conn);
        }
        free(h);
    }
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
