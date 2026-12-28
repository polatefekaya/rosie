/* Pure C17 Cross-Platform Universal PTY / ConPTY Bridge & Event-Driven Job Watcher. */
#ifndef _WIN32
#  ifdef __linux__
#    ifndef _GNU_SOURCE
#      define _GNU_SOURCE
#    endif
#  endif
#  ifndef _XOPEN_SOURCE
#    define _XOPEN_SOURCE 600
#  endif
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include "core/rosie_cu_pty.h"
#include "core/rosie_base.h"
#include "core/rosie_cu_memory.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#ifdef __linux__
#  include <sys/syscall.h>
#endif
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
extern char **environ;
#endif

/* ---------- Defense-in-depth: Bank-1 / sudo / dangerous-shell gate inside PTY execution ---------- */

static bool pty_cmd_is_blocked(const char *cmd) {
    if (!cmd || !*cmd) return false;

    /* Bank-1 default immutable safety constraints (rm -rf, curl|sh, dd, exfil, ...). */
    RosieCuMemory *mem = (RosieCuMemory *)calloc(1u, sizeof(RosieCuMemory));
    if (!mem) return true; /* fail closed on OOM */
    rosie_cu_mem_init(mem);
    const char *why = NULL;
    bool blocked = (rosie_cu_mem_check_gate(mem, 0u, "pty", cmd, &why) == ROSIE_GATE_BLOCKED);
    free(mem);
    if (blocked) return true;

    char low[640];
    size_t n = strlen(cmd);
    if (n >= sizeof(low)) n = sizeof(low) - 1u;
    for (size_t i = 0u; i < n; i++) low[i] = (char)tolower((unsigned char)cmd[i]);
    low[n] = '\0';

    if (strstr(low, ":(){") || strstr(low, "rm -rf /") || strstr(low, "rm -fr /") ||
        strstr(low, "--no-preserve-root") || strstr(low, "mkfs") || strstr(low, "of=/dev/")) {
        return true;
    }
    if ((strstr(low, "curl") || strstr(low, "wget")) &&
        (strstr(low, "|sh") || strstr(low, "| sh") || strstr(low, "|bash") || strstr(low, "| bash") ||
         strstr(low, "|zsh") || strstr(low, "| zsh") || strstr(low, "|iex") || strstr(low, "| iex") ||
         strstr(low, "invoke-expression"))) {
        return true;
    }

    /* Privilege escalation at any command boundary. */
    static const char *const k_priv[] = { "sudo", "doas", "pkexec", "su", "runas" };
    const char *p = low;
    while (*p) {
        while (*p && (isspace((unsigned char)*p) || *p == ';' || *p == '|' || *p == '&' ||
                      *p == '(' || *p == '`' || *p == '"' || *p == '\'' || *p == '{')) {
            p++;
        }
        if (!*p) break;
        const char *ts = p;
        while (*p && !isspace((unsigned char)*p) && *p != ';' && *p != '|' && *p != '&' &&
               *p != '(' && *p != ')' && *p != '`' && *p != '"' && *p != '\'') {
            p++;
        }
        const char *base = ts;
        for (const char *q = ts; q < p; q++) {
            if (*q == '/' || *q == '\\') base = q + 1;
        }
        size_t blen = (size_t)(p - base);
        if (blen > 4u && memcmp(base + blen - 4u, ".exe", 4) == 0) blen -= 4u;
        for (size_t k = 0u; k < ROSIE_ARRAY_LEN(k_priv); k++) {
            size_t klen = strlen(k_priv[k]);
            if (blen == klen && memcmp(base, k_priv[k], klen) == 0) return true;
        }
        if ((blen == 3u && memcmp(base, "env", 3) == 0) ||
            (blen == 5u && memcmp(base, "xargs", 5) == 0) ||
            (blen == 4u && memcmp(base, "exec", 4) == 0) ||
            (blen == 4u && memcmp(base, "nice", 4) == 0) ||
            (blen == 7u && memcmp(base, "command", 7) == 0) ||
            (blen == 7u && memcmp(base, "timeout", 7) == 0)) {
            continue;
        }
        while (*p && *p != ';' && *p != '|' && *p != '&' && *p != '\n' && *p != '\r' &&
               *p != '`' && !(*p == '$' && p[1] == '(')) {
            p++;
        }
        if (*p == '$' && p[1] == '(') p += 2;
    }
    return false;
}

#ifndef _WIN32
/* Build child envp in the parent BEFORE fork() so the child never calls async-signal-unsafe
 * setenv()/malloc between fork() and execve(). */
static char **pty_build_child_envp(bool include_ps1) {
    size_t count = 0u;
    if (environ) {
        while (environ[count]) count++;
    }
    char **envp = (char **)calloc(count + 4u, sizeof(char *));
    if (!envp) return NULL;
    size_t o = 0u;
    for (size_t i = 0u; i < count; i++) {
        const char *e = environ[i];
        if (!e) continue;
        if (strncmp(e, "TERM=", 5) == 0 || strncmp(e, "ROSIE_PTY_BRIDGE=", 17) == 0 ||
            (include_ps1 && strncmp(e, "PS1=", 4) == 0)) {
            continue;
        }
        char *d = rosie_strdup(e);
        if (d) envp[o++] = d;
    }
    char *t1 = rosie_strdup("TERM=xterm-256color");
    if (t1) envp[o++] = t1;
    char *t2 = rosie_strdup("ROSIE_PTY_BRIDGE=1");
    if (t2) envp[o++] = t2;
    if (include_ps1) {
        char *t3 = rosie_strdup("PS1=\033]133;A\007rosie$ \033]133;B\007");
        if (t3) envp[o++] = t3;
    }
    envp[o] = NULL;
    return envp;
}

static void pty_free_child_envp(char **envp) {
    if (!envp) return;
    for (size_t i = 0u; envp[i]; i++) free(envp[i]);
    free(envp);
}
#endif

/* ---------- Pure OSC 133 Shell Prompt Mark Parser (100% OS-Independent) ---------- */

void rosie_osc133_init(RosieOsc133Parser *p) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->state = ROSIE_PTY_STATE_IDLE_PROMPT;
}

static void osc133_commit(RosieOsc133Parser *p) {
    if (!p || p->osc_len < 5u) return;
    p->osc_buf[p->osc_len] = '\0';
    /* Match `133;A`, `133;B`, `133;C`, `133;D` or `133;D;<exit_code>` */
    if (strncmp(p->osc_buf, "133;", 4) != 0) return;
    char code = p->osc_buf[4];
    p->saw_osc133 = true;
    if (code == 'A' || code == 'B') {
        p->state = ROSIE_PTY_STATE_IDLE_PROMPT;
        p->ev_prompt_pending = true;
    } else if (code == 'C') {
        p->state = ROSIE_PTY_STATE_RUNNING_CMD;
        p->cmd_started_count++;
    } else if (code == 'D') {
        int ec = 0;
        if (p->osc_buf[5] == ';' && (isdigit((unsigned char)p->osc_buf[6]) || p->osc_buf[6] == '-')) {
            ec = atoi(p->osc_buf + 6);
        }
        p->last_exit_code = ec;
        p->cmd_finished_count++;
        p->state = ROSIE_PTY_STATE_IDLE_PROMPT;
        p->ev_cmd_done_pending = true;
    }
}

void rosie_osc133_feed(RosieOsc133Parser *p, const char *data, size_t len) {
    if (!p || !data || len == 0u) return;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)data[i];
        if (p->esc_stage == 0u) {
            if (c == 0x1bu) p->esc_stage = 1u;
        } else if (p->esc_stage == 1u) {
            if (c == ']') {
                p->esc_stage = 2u;
                p->osc_len = 0u;
            } else {
                p->esc_stage = 0u;
            }
        } else if (p->esc_stage == 2u) {
            if (c == 0x07u) {
                osc133_commit(p);
                p->esc_stage = 0u;
                p->osc_len = 0u;
            } else if (c == 0x1bu) {
                p->esc_stage = 3u;
            } else if (p->osc_len + 1u < sizeof(p->osc_buf)) {
                p->osc_buf[p->osc_len++] = (char)c;
            }
        } else if (p->esc_stage == 3u) {
            if (c == '\\') {
                osc133_commit(p);
            }
            p->esc_stage = 0u;
            p->osc_len = 0u;
        }
    }
}

/* ---------- Cross-Platform PTY / ConPTY Session ---------- */

struct RosiePtySession {
    char               name[64];
    char               raw_ring[ROSIE_PTY_RING_CAP];
    size_t             raw_len;
    size_t             cmd_start_offset;
    RosieOsc133Parser  osc;
    RosieCuTermTracker term;
    bool               exit_event_emitted;
    int64_t            last_io_us;
#ifdef _WIN32
    HANDLE             h_proc;
    HANDLE             h_in_wr;
    HANDLE             h_out_rd;
    void              *hpcon; /* optional HPCON when ConPTY is active */
    bool               has_conpty;
#else
    int                master_fd;
    pid_t              child_pid;
#endif
};

static void pty_ring_append(RosiePtySession *s, const char *buf, size_t n) {
    if (!s || !buf || n == 0u) return;
    if (n >= ROSIE_PTY_RING_CAP) {
        buf += (n - (ROSIE_PTY_RING_CAP - 1u));
        n = ROSIE_PTY_RING_CAP - 1u;
        s->raw_len = 0u;
        s->cmd_start_offset = 0u;
    } else if (s->raw_len + n >= ROSIE_PTY_RING_CAP) {
        size_t drop = (s->raw_len + n) - (ROSIE_PTY_RING_CAP - 1u);
        if (drop > s->raw_len) drop = s->raw_len;
        memmove(s->raw_ring, s->raw_ring + drop, s->raw_len - drop);
        s->raw_len -= drop;
        s->cmd_start_offset = (s->cmd_start_offset > drop) ? (s->cmd_start_offset - drop) : 0u;
    }
    memcpy(s->raw_ring + s->raw_len, buf, n);
    s->raw_len += n;
    s->raw_ring[s->raw_len] = '\0';
}

#ifdef _WIN32
typedef HRESULT (WINAPI *PfnCreatePseudoConsole)(COORD, HANDLE, HANDLE, DWORD, void **);
typedef void    (WINAPI *PfnClosePseudoConsole)(void *);
#endif

RosiePtySession *rosie_pty_spawn(const char *name, const char *cmd_opt, const char *cwd_opt) {
    if (cmd_opt && *cmd_opt && pty_cmd_is_blocked(cmd_opt)) return NULL;
    RosiePtySession *s = (RosiePtySession *)calloc(1u, sizeof(RosiePtySession));
    if (!s) return NULL;
    rosie_strlcpy(s->name, (name && *name) ? name : "term", sizeof(s->name));
    rosie_osc133_init(&s->osc);
    rosie_cu_term_init(&s->term);
    s->last_io_us = rosie_time_monotonic_us();

#ifdef _WIN32
    SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };
    HANDLE in_rd = NULL, in_wr = NULL, out_rd = NULL, out_wr = NULL;
    if (!CreatePipe(&in_rd, &in_wr, &sa, 0) || !CreatePipe(&out_rd, &out_wr, &sa, 0)) {
        if (in_rd) CloseHandle(in_rd);
        if (in_wr) CloseHandle(in_wr);
        if (out_rd) CloseHandle(out_rd);
        if (out_wr) CloseHandle(out_wr);
        free(s);
        return NULL;
    }
    SetHandleInformation(in_wr, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput  = in_rd;
    si.hStdOutput = out_wr;
    si.hStdError  = out_wr;

    char cmdline[512];
    if (cmd_opt && *cmd_opt) {
        snprintf(cmdline, sizeof(cmdline), "cmd.exe /C %s", cmd_opt);
    } else {
        rosie_strlcpy(cmdline, "cmd.exe", sizeof(cmdline));
    }

    if (!CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, (cwd_opt && *cwd_opt) ? cwd_opt : NULL, &si, &pi)) {
        CloseHandle(in_rd); CloseHandle(in_wr);
        CloseHandle(out_rd); CloseHandle(out_wr);
        free(s);
        return NULL;
    }
    CloseHandle(in_rd);
    CloseHandle(out_wr);
    CloseHandle(pi.hThread);
    s->h_proc   = pi.hProcess;
    s->h_in_wr  = in_wr;
    s->h_out_rd = out_rd;
    if (cmd_opt && *cmd_opt) s->osc.state = ROSIE_PTY_STATE_RUNNING_CMD;
    return s;
#else
    int pt_flags = O_RDWR | O_NOCTTY;
#ifdef O_CLOEXEC
    pt_flags |= O_CLOEXEC;
#endif
    int mfd = posix_openpt(pt_flags);
    if (mfd < 0) {
        mfd = posix_openpt(O_RDWR | O_NOCTTY);
    }
    if (mfd < 0) { free(s); return NULL; }
    {
        int fdfl = fcntl(mfd, F_GETFD);
        if (fdfl >= 0) (void)fcntl(mfd, F_SETFD, fdfl | FD_CLOEXEC);
    }
    if (grantpt(mfd) != 0 || unlockpt(mfd) != 0) {
        close(mfd);
        free(s);
        return NULL;
    }
    char slave_path[128];
#ifdef __linux__
    if (ptsname_r(mfd, slave_path, sizeof(slave_path)) != 0) {
        close(mfd);
        free(s);
        return NULL;
    }
#else
    char *sname = ptsname(mfd);
    if (!sname) { close(mfd); free(s); return NULL; }
    rosie_strlcpy(slave_path, sname, sizeof(slave_path));
#endif

    /* Set a clean wide PTY size so lines don't wrap awkwardly */
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_col = 160;
    ws.ws_row = 40;
    (void)ioctl(mfd, TIOCSWINSZ, &ws);

    char **child_envp = pty_build_child_envp(!(cmd_opt && *cmd_opt));
    if (!child_envp) {
        close(mfd);
        free(s);
        return NULL;
    }

    pid_t pid = fork();
    if (pid < 0) {
        pty_free_child_envp(child_envp);
        close(mfd);
        free(s);
        return NULL;
    }
    if (pid == 0) {
        close(mfd);
        (void)setsid();
        int sfd = open(slave_path, O_RDWR);
        if (sfd < 0) _exit(127);
#ifdef TIOCSCTTY
        (void)ioctl(sfd, TIOCSCTTY, 0);
#endif
        struct termios tio;
        if (tcgetattr(sfd, &tio) == 0) {
            /* Disable echo on non-interactive commands? Keep canonical terminal semantics clean */
            tio.c_lflag &= ~(tcflag_t)ECHO;
            (void)tcsetattr(sfd, TCSANOW, &tio);
        }
        (void)dup2(sfd, STDIN_FILENO);
        (void)dup2(sfd, STDOUT_FILENO);
        (void)dup2(sfd, STDERR_FILENO);
        if (sfd > 2) close(sfd);
#if defined(__linux__) && defined(__NR_close_range)
        if (syscall(__NR_close_range, 3u, ~0u, 0u) != 0)
#endif
        {
            long max_fd = sysconf(_SC_OPEN_MAX);
            if (max_fd < 0 || max_fd > 4096L) max_fd = 4096L;
            for (int fd = 3; fd < (int)max_fd; fd++) {
                close(fd);
            }
        }
        if (cwd_opt && *cwd_opt) {
            if (chdir(cwd_opt) != 0) { /* continue in inherited cwd */ }
        }
        if (cmd_opt && *cmd_opt) {
            char *const cargv[] = { (char *)"sh", (char *)"-c", (char *)cmd_opt, NULL };
            execve("/bin/sh", cargv, child_envp);
        } else {
            /* Interactive POSIX sh with deterministic OSC 133 prompt marks (PS1 set in envp)! */
            char *const iargv[] = { (char *)"sh", (char *)"+m", NULL };
            execve("/bin/sh", iargv, child_envp);
        }
        _exit(127);
    }
    pty_free_child_envp(child_envp);

    int flags = fcntl(mfd, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(mfd, F_SETFL, flags | O_NONBLOCK);
    s->master_fd = mfd;
    s->child_pid = pid;
    if (cmd_opt && *cmd_opt) s->osc.state = ROSIE_PTY_STATE_RUNNING_CMD;
    return s;
#endif
}

static void pty_check_child_exit(RosiePtySession *s) {
    if (!s || s->osc.state == ROSIE_PTY_STATE_EXITED) return;
#ifdef _WIN32
    if (s->h_proc) {
        DWORD ec = 0;
        if (WaitForSingleObject(s->h_proc, 0) == WAIT_OBJECT_0) {
            GetExitCodeProcess(s->h_proc, &ec);
            s->osc.last_exit_code = (int)ec;
            s->osc.state = ROSIE_PTY_STATE_EXITED;
        }
    }
#else
    if (s->child_pid > 0) {
        int st = 0;
        pid_t r = waitpid(s->child_pid, &st, WNOHANG);
        if (r == s->child_pid) {
            if (WIFEXITED(st)) s->osc.last_exit_code = WEXITSTATUS(st);
            else if (WIFSIGNALED(st)) s->osc.last_exit_code = 128 + WTERMSIG(st);
            s->osc.state = ROSIE_PTY_STATE_EXITED;
            s->child_pid = -1;
        }
    }
#endif
}

size_t rosie_pty_pump(RosiePtySession *s, int wait_ms) {
    if (!s) return 0u;
    size_t total = 0u;
    char chunk[2048];

#ifdef _WIN32
    if (s->h_out_rd) {
        int elapsed = 0;
        for (;;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(s->h_out_rd, NULL, 0, NULL, &avail, NULL)) break;
            if (avail > 0) {
                DWORD to_read = avail < (DWORD)sizeof(chunk) ? avail : (DWORD)sizeof(chunk);
                DWORD got = 0;
                if (ReadFile(s->h_out_rd, chunk, to_read, &got, NULL) && got > 0) {
                    pty_ring_append(s, chunk, (size_t)got);
                    rosie_osc133_feed(&s->osc, chunk, (size_t)got);
                    total += (size_t)got;
                    s->last_io_us = rosie_time_monotonic_us();
                    continue;
                }
                break;
            }
            if (total > 0u || elapsed >= wait_ms) break;
            Sleep(10);
            elapsed += 10;
        }
    }
#else
    if (s->master_fd >= 0) {
        if (wait_ms > 0) {
            struct pollfd pfd;
            pfd.fd = s->master_fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            (void)poll(&pfd, 1, wait_ms);
        }
        for (int iter = 0; iter < 16; iter++) {
            ssize_t n = read(s->master_fd, chunk, sizeof(chunk));
            if (n > 0) {
                pty_ring_append(s, chunk, (size_t)n);
                rosie_osc133_feed(&s->osc, chunk, (size_t)n);
                total += (size_t)n;
                s->last_io_us = rosie_time_monotonic_us();
            } else {
                break;
            }
        }
    }
#endif
    pty_check_child_exit(s);
    return total;
}

bool rosie_pty_write(RosiePtySession *s, const char *data, size_t len) {
    if (!s || !data || len == 0u) return false;
    pty_check_child_exit(s);
    if (s->osc.state == ROSIE_PTY_STATE_EXITED) return false;
    s->cmd_start_offset = s->raw_len;
    s->osc.ev_cmd_done_pending = false;
    s->osc.ev_prompt_pending   = false;
    s->osc.state = ROSIE_PTY_STATE_RUNNING_CMD;
    s->last_io_us = rosie_time_monotonic_us();

#ifdef _WIN32
    if (!s->h_in_wr) return false;
    DWORD written = 0;
    return WriteFile(s->h_in_wr, data, (DWORD)len, &written, NULL) && written == (DWORD)len;
#else
    if (s->master_fd < 0) return false;
    size_t sent = 0u;
    while (sent < len) {
        ssize_t n = write(s->master_fd, data + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) { rosie_sleep_ms(5); continue; }
            return false;
        }
        sent += (size_t)n;
    }
    return true;
#endif
}

bool rosie_pty_send_line(RosiePtySession *s, const char *line) {
    if (!s || !line) return false;
    if (pty_cmd_is_blocked(line)) return false;
    /* Wrap non-empty commands on POSIX interactive shells with deterministic OSC 133 C/D markers
     * ONLY when sending raw shell commands; for plain send_line we append '\n' transparently. */
    size_t len = strlen(line);
    char *buf = (char *)malloc(len + 2u);
    if (!buf) return false;
    memcpy(buf, line, len);
    buf[len] = '\n';
    buf[len + 1u] = '\0';
    bool ok = rosie_pty_write(s, buf, len + 1u);
    free(buf);
    return ok;
}

size_t rosie_pty_read_clean(RosiePtySession *s, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!s) return 0u;
    (void)rosie_pty_pump(s, 0);
    const char *src = (s->cmd_start_offset < s->raw_len) ? (s->raw_ring + s->cmd_start_offset) : s->raw_ring;
    if (!src || !*src) src = s->raw_ring;
    if (!src || !*src) return 0u;

    char cleaned[4096];
    (void)rosie_cu_term_strip_ansi(src, cleaned, sizeof(cleaned));
    rosie_cu_term_reset(&s->term);
    (void)rosie_cu_term_update(&s->term, cleaned, NULL, 0u);
    size_t n = rosie_cu_term_tail(&s->term, 24u, out, out_cap);
    if (n == 0u && cleaned[0]) {
        rosie_strlcpy(out, cleaned, out_cap);
        rosie_str_trim_inplace(out);
        n = strlen(out);
    }
    return n;
}

bool rosie_pty_wait_settled(RosiePtySession *s, int timeout_ms,
                            int *exit_code_out, char *out, size_t out_cap) {
    if (!s) return false;
    if (timeout_ms <= 0) timeout_ms = 3000;
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000LL;
    int quiet_ticks = 0;

    while (rosie_time_monotonic_us() < deadline) {
        size_t got = rosie_pty_pump(s, 25);
        if (s->osc.ev_cmd_done_pending || s->osc.state == ROSIE_PTY_STATE_EXITED) {
            /* Drain any final trailing bytes right after marker/exit */
            (void)rosie_pty_pump(s, 15);
            break;
        }
        if (s->osc.ev_prompt_pending && s->raw_len > s->cmd_start_offset) {
            (void)rosie_pty_pump(s, 15);
            break;
        }
        if (got == 0u) {
            quiet_ticks++;
            if (quiet_ticks >= 6 && s->raw_len > s->cmd_start_offset) {
                char probe[512] = "";
                (void)rosie_pty_read_clean(s, probe, sizeof(probe));
                if (rosie_cu_term_is_prompt_ready(probe) || quiet_ticks >= 12) {
                    s->osc.state = ROSIE_PTY_STATE_IDLE_PROMPT;
                    break;
                }
            }
        } else {
            quiet_ticks = 0;
        }
    }

    if (exit_code_out) *exit_code_out = s->osc.last_exit_code;
    if (out && out_cap > 0u) (void)rosie_pty_read_clean(s, out, out_cap);
    return (s->osc.state == ROSIE_PTY_STATE_IDLE_PROMPT || s->osc.state == ROSIE_PTY_STATE_EXITED);
}

RosiePtyState rosie_pty_state(RosiePtySession *s) {
    if (!s) return ROSIE_PTY_STATE_CLOSED;
    (void)rosie_pty_pump(s, 0);
    return s->osc.state;
}

int rosie_pty_last_exit_code(const RosiePtySession *s) {
    return s ? s->osc.last_exit_code : -1;
}

const char *rosie_pty_name(const RosiePtySession *s) {
    return s ? s->name : "";
}

void rosie_pty_close(RosiePtySession *s) {
    if (!s) return;
#ifdef _WIN32
    if (s->h_proc) {
        if (WaitForSingleObject(s->h_proc, 100) != WAIT_OBJECT_0) {
            TerminateProcess(s->h_proc, 0);
        }
        CloseHandle(s->h_proc);
    }
    if (s->h_in_wr)  CloseHandle(s->h_in_wr);
    if (s->h_out_rd) CloseHandle(s->h_out_rd);
#else
    if (s->child_pid > 0) {
        (void)kill(s->child_pid, SIGTERM);
        for (int i = 0; i < 15; i++) {
            int st = 0;
            if (waitpid(s->child_pid, &st, WNOHANG) == s->child_pid) { s->child_pid = -1; break; }
            rosie_sleep_ms(10);
        }
        if (s->child_pid > 0) {
            (void)kill(s->child_pid, SIGKILL);
            int st = 0;
            (void)waitpid(s->child_pid, &st, 0);
        }
    }
    if (s->master_fd >= 0) close(s->master_fd);
#endif
    free(s);
}

/* ---------- Multi-Session PTY Manager + RosieBridgeProvider Integration ---------- */

void rosie_pty_mgr_init(RosiePtyManager *m) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
}

void rosie_pty_mgr_shutdown(RosiePtyManager *m) {
    if (!m) return;
    for (uint32_t i = 0u; i < m->count; i++) {
        rosie_pty_close(m->sessions[i]);
        m->sessions[i] = NULL;
    }
    m->count = 0u;
    m->active_name[0] = '\0';
}

RosiePtySession *rosie_pty_mgr_find(RosiePtyManager *m, const char *name) {
    if (!m || m->count == 0u) return NULL;
    if (!name || !*name) {
        if (m->active_name[0]) {
            for (uint32_t i = 0u; i < m->count; i++) {
                if (strcmp(m->sessions[i]->name, m->active_name) == 0) return m->sessions[i];
            }
        }
        return m->sessions[m->count - 1u];
    }
    for (uint32_t i = 0u; i < m->count; i++) {
        if (rosie_str_ieq(m->sessions[i]->name, name)) return m->sessions[i];
    }
    return NULL;
}

RosiePtySession *rosie_pty_mgr_spawn(RosiePtyManager *m, const char *name,
                                     const char *cmd_opt, const char *cwd_opt) {
    if (!m) return NULL;
    const char *sname = (name && *name) ? name : "default";
    (void)rosie_pty_mgr_close(m, sname);
    if (m->count >= ROSIE_PTY_MAX_SESSIONS) return NULL;

    RosiePtySession *s = rosie_pty_spawn(sname, cmd_opt, cwd_opt);
    if (!s) return NULL;
    m->sessions[m->count++] = s;
    rosie_strlcpy(m->active_name, s->name, sizeof(m->active_name));
    return s;
}

bool rosie_pty_mgr_close(RosiePtyManager *m, const char *name) {
    if (!m || !name || !*name) return false;
    for (uint32_t i = 0u; i < m->count; i++) {
        if (rosie_str_ieq(m->sessions[i]->name, name)) {
            rosie_pty_close(m->sessions[i]);
            if (i + 1u < m->count) {
                memmove(&m->sessions[i], &m->sessions[i + 1u],
                        (m->count - i - 1u) * sizeof(RosiePtySession *));
            }
            m->count--;
            m->sessions[m->count] = NULL;
            return true;
        }
    }
    return false;
}

static int pty_hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool pty_json_get_str(const char *json, const char *key, char *out, size_t cap) {
    if (!json || !key || !out || cap == 0u) return false;
    out[0] = '\0';
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == ':' || *p == '\t')) p++;
    if (*p != '"') return false;
    p++;
    size_t k = 0u;
    while (*p && *p != '"' && k + 1u < cap) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                int h0 = pty_hex_nibble(p[1]), h1 = pty_hex_nibble(p[2]);
                int h2 = pty_hex_nibble(p[3]), h3 = pty_hex_nibble(p[4]);
                if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
                    uint32_t cp = ((uint32_t)h0 << 12) | ((uint32_t)h1 << 8) |
                                  ((uint32_t)h2 << 4) | (uint32_t)h3;
                    p += 5;
                    char u8[4];
                    size_t ulen = (cp == 0u) ? 0u : rosie_utf8_encode(cp, u8);
                    if (ulen > 0u && k + ulen < cap) {
                        memcpy(out + k, u8, ulen);
                        k += ulen;
                    }
                    continue;
                }
            }
            char c = *p++;
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            out[k++] = c;
        } else {
            out[k++] = *p++;
        }
    }
    out[k] = '\0';
    return true;
}

static bool pty_prov_is_ready(void *ctx) {
    return ctx != NULL; /* PTY manager can spawn sessions on demand anytime */
}

static bool pty_prov_read(void *ctx, char *out, size_t out_cap, int timeout_ms) {
    (void)timeout_ms;
    RosiePtyManager *m = (RosiePtyManager *)ctx;
    RosiePtySession *s = rosie_pty_mgr_find(m, NULL);
    return s && rosie_pty_read_clean(s, out, out_cap) > 0u;
}

static size_t pty_prov_format_tools(void *ctx, char *out, size_t out_cap) {
    RosiePtyManager *m = (RosiePtyManager *)ctx;
    int n = snprintf(out, out_cap,
        "  - pty_run: Run command in background PTY session (args: {\"session\":\"name\",\"cmd\":\"...\"})\n"
        "  - pty_send: Send line to live PTY session & wait for output (args: {\"session\":\"name\",\"input\":\"...\"})\n"
        "  - pty_read: Read clean output tail of PTY session (args: {\"session\":\"name\"}) [active=%u]\n",
        m ? m->count : 0u);
    return (n > 0 && (size_t)n < out_cap) ? (size_t)n : strlen(out);
}

static bool pty_prov_call_tool(void *ctx, const char *tool_name, const char *args_json,
                               char *out, size_t out_cap, int timeout_ms) {
    RosiePtyManager *m = (RosiePtyManager *)ctx;
    if (!m || !tool_name || !out || out_cap == 0u) return false;
    char sess[64] = "default";
    (void)pty_json_get_str(args_json, "session", sess, sizeof(sess));
    if (!sess[0]) rosie_strlcpy(sess, "default", sizeof(sess));

    if (rosie_str_ieq(tool_name, "pty_run")) {
        char cmd[384] = "";
        if (!pty_json_get_str(args_json, "cmd", cmd, sizeof(cmd)) || !cmd[0]) {
            (void)pty_json_get_str(args_json, "command", cmd, sizeof(cmd));
        }
        if (!cmd[0]) return false;
        if (pty_cmd_is_blocked(cmd)) {
            rosie_strlcpy(out, "[pty blocked: forbidden command]", out_cap);
            return false;
        }
        RosiePtySession *s = rosie_pty_mgr_spawn(m, sess, cmd, NULL);
        if (!s) return false;
        int ec = 0;
        char body[768] = "";
        (void)rosie_pty_wait_settled(s, timeout_ms > 0 ? timeout_ms : 4000, &ec, body, sizeof(body));
        snprintf(out, out_cap, "[pty:%s exit=%d]\n%s", s->name, ec, body);
        return true;
    }
    if (rosie_str_ieq(tool_name, "pty_send")) {
        char inp[384] = "";
        if (!pty_json_get_str(args_json, "input", inp, sizeof(inp)) || !inp[0]) {
            (void)pty_json_get_str(args_json, "cmd", inp, sizeof(inp));
        }
        if (!inp[0]) return false;
        if (pty_cmd_is_blocked(inp)) {
            rosie_strlcpy(out, "[pty blocked: forbidden command]", out_cap);
            return false;
        }
        RosiePtySession *s = rosie_pty_mgr_find(m, sess);
        if (!s) s = rosie_pty_mgr_spawn(m, sess, NULL, NULL);
        if (!s) return false;
        /* Drain initial prompt if brand new */
        (void)rosie_pty_pump(s, 30);
        if (!rosie_pty_send_line(s, inp)) return false;
        int ec = 0;
        char body[768] = "";
        (void)rosie_pty_wait_settled(s, timeout_ms > 0 ? timeout_ms : 3000, &ec, body, sizeof(body));
        snprintf(out, out_cap, "[pty:%s exit=%d]\n%s", s->name, ec, body);
        return true;
    }
    if (rosie_str_ieq(tool_name, "pty_read")) {
        RosiePtySession *s = rosie_pty_mgr_find(m, sess);
        if (!s) return false;
        (void)rosie_pty_read_clean(s, out, out_cap);
        return true;
    }
    return false;
}

static bool pty_prov_poll_event(void *ctx, RosieBridgeEvent *ev_out) {
    RosiePtyManager *m = (RosiePtyManager *)ctx;
    if (!m || !ev_out) return false;
    for (uint32_t i = 0u; i < m->count; i++) {
        RosiePtySession *s = m->sessions[i];
        (void)rosie_pty_pump(s, 0);
        if (s->osc.ev_cmd_done_pending) {
            s->osc.ev_cmd_done_pending = false;
            ev_out->kind        = ROSIE_BR_EV_CMD_DONE;
            ev_out->source_kind = ROSIE_BR_KIND_PTY;
            rosie_strlcpy(ev_out->session, s->name, sizeof(ev_out->session));
            ev_out->exit_code   = s->osc.last_exit_code;
            ev_out->ts_us       = (uint64_t)rosie_time_monotonic_us();
            char tail[180] = "";
            (void)rosie_pty_read_clean(s, tail, sizeof(tail));
            snprintf(ev_out->summary, sizeof(ev_out->summary), "PTY %s command done (exit=%d): %.140s",
                     s->name, s->osc.last_exit_code, tail);
            return true;
        }
        if (s->osc.state == ROSIE_PTY_STATE_EXITED && !s->exit_event_emitted) {
            s->exit_event_emitted = true;
            ev_out->kind        = ROSIE_BR_EV_PROCESS_EXIT;
            ev_out->source_kind = ROSIE_BR_KIND_PTY;
            rosie_strlcpy(ev_out->session, s->name, sizeof(ev_out->session));
            ev_out->exit_code   = s->osc.last_exit_code;
            ev_out->ts_us       = (uint64_t)rosie_time_monotonic_us();
            char tail[180] = "";
            (void)rosie_pty_read_clean(s, tail, sizeof(tail));
            snprintf(ev_out->summary, sizeof(ev_out->summary), "PTY %s exited (code=%d): %.140s",
                     s->name, s->osc.last_exit_code, tail);
            return true;
        }
    }
    return false;
}

bool rosie_pty_mgr_attach(RosieBridgeRegistry *reg, RosiePtyManager *m, int priority) {
    if (!reg || !m) return false;
    RosieBridgeProvider prov;
    memset(&prov, 0, sizeof(prov));
    prov.name         = "pty";
    prov.kind         = ROSIE_BR_KIND_PTY;
    prov.caps         = ROSIE_BR_CAP_READ | ROSIE_BR_CAP_TOOLS | ROSIE_BR_CAP_EVENTS | ROSIE_BR_CAP_BACKGROUND;
    prov.priority     = priority;
    prov.ctx          = m;
    prov.is_ready     = pty_prov_is_ready;
    prov.read_text    = pty_prov_read;
    prov.format_tools = pty_prov_format_tools;
    prov.call_tool    = pty_prov_call_tool;
    prov.poll_event   = pty_prov_poll_event;
    return rosie_bridges_register(reg, &prov);
}
