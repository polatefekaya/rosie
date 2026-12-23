/* Pure C17 Platform-Agnostic OS Runtime Services Vtable (Block 8).
 *
 * Wraps native OS primitives (timers, persistent scheduling, actionable notifications,
 * sleep inhibition / idle detection, and window lifecycle events) behind one portable
 * C17 contract so the core engine never spins busy-loops or duplicates OS daemons:
 *   - Linux   : timerfd+epoll, systemd --user D-Bus, org.freedesktop.Notifications,
 *               login1 Inhibitor + ext-idle-notify-v1, ext-foreign-toplevel-list-v1
 *   - Windows : CreateThreadpoolTimer, Task Scheduler COM, WinRT Toast Actions,
 *               SetThreadExecutionState + GetLastInputInfo, SetWinEventHook
 */
#ifndef ROSIE_CORE_OS_SERVICES_H
#define ROSIE_CORE_OS_SERVICES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t RosieTimerId;

typedef enum {
    ROSIE_NOTIFY_LOW = 0,
    ROSIE_NOTIFY_NORMAL = 1,
    ROSIE_NOTIFY_CRITICAL = 2
} RosieNotifyUrgency;

typedef enum {
    ROSIE_WIN_EVT_OPENED = 0,
    ROSIE_WIN_EVT_CLOSED = 1,
    ROSIE_WIN_EVT_FOCUSED = 2,
    ROSIE_WIN_EVT_MOVED = 3,
    ROSIE_WIN_EVT_TITLE = 4
} RosieWinEventKind;

typedef struct {
    const char *id;     /* machine action key, e.g. "approve", "deny", "focus" */
    const char *label;  /* human button label */
} RosieNotifyAction;

typedef void (*RosieTimerCb)(RosieTimerId id, void *user);
typedef void (*RosieNotifyActionCb)(uint32_t notif_id, const char *action_id, void *user);
typedef void (*RosieWinEventCb)(RosieWinEventKind kind, uint64_t win_id,
                                const char *app_id, const char *title, void *user);

typedef struct RosieOsServices {
    const char *name;

    /* Monotonic clock in microseconds (never jumps backward). */
    uint64_t (*monotonic_us)(void);

    /* Precision kernel timers (0% idle CPU). Returns 0 on failure. */
    RosieTimerId (*timer_arm)(uint32_t delay_ms, uint32_t interval_ms,
                              RosieTimerCb cb, void *user);
    void (*timer_cancel)(RosieTimerId id);

    /* Persistent OS scheduler (systemd --user / Windows Task Scheduler). */
    bool (*schedule_add)(const char *job_id, const char *spec, const char *command);
    bool (*schedule_remove)(const char *job_id);

    /* Native actionable OS notification (D-Bus / WinRT Toast). Returns notif_id or 0. */
    uint32_t (*notify_send)(const char *title, const char *body,
                            RosieNotifyUrgency urgency,
                            const RosieNotifyAction *actions, size_t n_actions,
                            RosieNotifyActionCb cb, void *user);
    void (*notify_close)(uint32_t notif_id);

    /* Power & user-idle awareness (drops capture FPS to 0 when locked/idle). */
    uint32_t (*inhibit_sleep_acquire)(const char *reason);
    void (*inhibit_sleep_release)(uint32_t cookie);
    uint64_t (*user_idle_ms)(void);

    /* OS-pushed window lifecycle events (zero polling). */
    bool (*subscribe_window_events)(RosieWinEventCb cb, void *user);
    void (*unsubscribe_window_events)(void);
} RosieOsServices;

/* Portable monotonic clock helper (always available even without an OS backend). */
uint64_t rosie_cu_monotonic_us(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_OS_SERVICES_H */
