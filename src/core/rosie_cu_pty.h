/* Pure C17 Cross-Platform Universal PTY / ConPTY Bridge & Event-Driven Job Watcher (`RosiePtyManager`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland dependencies:
 *   - Linux / macOS: POSIX `posix_openpt` + `fork` + `setsid` + `poll` + `waitpid` (zero `-lutil`!)
 *   - Windows      : Native Win32 `ConPTY` (`CreatePseudoConsole`, dynamic load) with anonymous-pipe fallback
 *
 * Capabilities:
 *   - Full OSC 133 Shell Integration parser (`\x1b]133;A|B|C|D;<exit>\x07` or `ST`):
 *       deterministic CommandStart / CommandDone(exit_code) / PromptReady events at 0 ms!
 *   - Reuses `RosieCuTermTracker` for lossless ANSI stripping, spinner rejection, and calm settle
 *   - Background command injection (`send_line`) with ZERO window focus theft or cursor movement
 *   - Multi-session manager (up to 8 live named PTY sessions) registering directly into
 *     `RosieBridgeRegistry` as a `ROSIE_BR_KIND_PTY` + `ROSIE_BR_CAP_EVENTS` provider!
 */
#ifndef ROSIE_CORE_CU_PTY_H
#define ROSIE_CORE_CU_PTY_H

#include "core/rosie_cu_bridges.h"
#include "core/rosie_cu_term.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_PTY_MAX_SESSIONS 8
#define ROSIE_PTY_RING_CAP     16384

typedef enum {
    ROSIE_PTY_STATE_CLOSED = 0,
    ROSIE_PTY_STATE_IDLE_PROMPT, /* settled at shell/REPL prompt (OSC 133 A/B or calm prompt) */
    ROSIE_PTY_STATE_RUNNING_CMD, /* command actively executing (OSC 133 C or active output) */
    ROSIE_PTY_STATE_EXITED       /* child process exited */
} RosiePtyState;

typedef struct RosiePtySession RosiePtySession;

/* Pure unit-testable OSC 133 stream state machine (no OS handles required). */
typedef struct {
    RosiePtyState state;
    int           last_exit_code;
    uint32_t      cmd_started_count;
    uint32_t      cmd_finished_count;
    bool          saw_osc133;
    bool          ev_cmd_done_pending;
    bool          ev_prompt_pending;
    /* Incremental escape parser state across arbitrary chunk boundaries */
    uint8_t       esc_stage; /* 0=normal, 1=saw ESC, 2=in OSC, 3=OSC saw ESC */
    char          osc_buf[64];
    size_t        osc_len;
} RosieOsc133Parser;

void rosie_osc133_init(RosieOsc133Parser *p);
void rosie_osc133_feed(RosieOsc133Parser *p, const char *data, size_t len);

/* Single interactive PTY / ConPTY session lifecycle */
RosiePtySession *rosie_pty_spawn(const char *name, const char *cmd_opt, const char *cwd_opt);
void             rosie_pty_close(RosiePtySession *s);

/* Non-blocking drain of pending PTY bytes -> updates OSC 133 parser + clean ring buffer. */
size_t           rosie_pty_pump(RosiePtySession *s, int wait_ms);

/* Background input injection (adds '\n' automatically in send_line). */
bool             rosie_pty_write(RosiePtySession *s, const char *data, size_t len);
bool             rosie_pty_send_line(RosiePtySession *s, const char *line);

/* Read cleaned (ANSI-stripped, spinner-free) recent output tail. */
size_t           rosie_pty_read_clean(RosiePtySession *s, char *out, size_t out_cap);

/* Wait at 0% GPU until OSC 133 command completion, child exit, or quiet settle (`timeout_ms`). */
bool             rosie_pty_wait_settled(RosiePtySession *s, int timeout_ms,
                                        int *exit_code_out, char *out, size_t out_cap);

RosiePtyState    rosie_pty_state(RosiePtySession *s);
int              rosie_pty_last_exit_code(const RosiePtySession *s);
const char      *rosie_pty_name(const RosiePtySession *s);

/* Multi-session PTY & Background Job Manager (registers cleanly into RosieBridgeRegistry!). */
typedef struct {
    RosiePtySession *sessions[ROSIE_PTY_MAX_SESSIONS];
    uint32_t         count;
    char             active_name[64];
} RosiePtyManager;

void             rosie_pty_mgr_init(RosiePtyManager *m);
void             rosie_pty_mgr_shutdown(RosiePtyManager *m);
RosiePtySession *rosie_pty_mgr_spawn(RosiePtyManager *m, const char *name,
                                     const char *cmd_opt, const char *cwd_opt);
RosiePtySession *rosie_pty_mgr_find(RosiePtyManager *m, const char *name);
bool             rosie_pty_mgr_close(RosiePtyManager *m, const char *name);

/* Register `RosiePtyManager` into `RosieBridgeRegistry` (tools: `pty_run`, `pty_send`, `pty_read`,
 * `pty_watch`; background event polling for OSC 133 completion & process exit). */
bool rosie_pty_mgr_attach(RosieBridgeRegistry *reg, RosiePtyManager *m, int priority);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_PTY_H */
