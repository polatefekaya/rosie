/* Pure C17 Universal OS Control Plane & Hardware Abstraction Layer (`src/core/rosie_os_control.c`). */
#ifndef _WIN32
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif

#include "core/rosie_os_control.h"

#include "core/rosie_os_actions.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* ---------- 1. Portable Verb Catalog, Safety Classification & Arg Hygiene ---------- */

typedef struct {
    const char *verb;
    uint32_t    need_cap;
    bool        always_tier2;
    bool        allow_spaces_a1;
    bool        allow_path_a1;
} RosieOsVerbSpec;

static const RosieOsVerbSpec k_os_verbs[] = {
    /* Audio */
    { "sys.audio.status",      ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.audio.volume",      ROSIE_CAP_DESKTOP_ACT, false, false, false },
    { "sys.audio.mute",        ROSIE_CAP_DESKTOP_ACT, false, false, false },
    { "sys.audio.mic_mute",    ROSIE_CAP_DESKTOP_ACT, false, false, false },
    { "sys.audio.sinks",       ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.audio.set_sink",    ROSIE_CAP_DESKTOP_ACT, false, true,  false },
    /* Display */
    { "sys.display.brightness",ROSIE_CAP_DESKTOP_ACT, false, false, false },
    { "sys.display.list",      ROSIE_CAP_OS_READ,     false, false, false },
    /* Network & Bluetooth */
    { "sys.net.status",        ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.net.ip",            ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.net.wifi",          ROSIE_CAP_DESKTOP_ACT, false, true,  false },
    { "sys.bt.status",         ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.bt.power",          ROSIE_CAP_DESKTOP_ACT, false, false, false },
    { "sys.bt.devices",        ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.bt.connect",        ROSIE_CAP_DESKTOP_ACT, false, true,  false },
    { "sys.bt.disconnect",     ROSIE_CAP_DESKTOP_ACT, false, true,  false },
    /* Power & Session */
    { "sys.power.battery",     ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.power.profile",     ROSIE_CAP_DESKTOP_ACT, false, false, false },
    { "sys.power.lock",        ROSIE_CAP_DESKTOP_ACT, false, false, false },
    { "sys.power.sleep",       ROSIE_CAP_OS_EXEC,     true,  false, false },
    { "sys.power.reboot",      ROSIE_CAP_OS_EXEC,     true,  false, false },
    { "sys.power.shutdown",    ROSIE_CAP_OS_EXEC,     true,  false, false },
    /* Windows & Workspaces */
    { "sys.win.list",          ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.win.focus",         ROSIE_CAP_DESKTOP_ACT, false, true,  false },
    { "sys.win.close",         ROSIE_CAP_DESKTOP_ACT, true,  true,  false },
    { "sys.win.workspace",     ROSIE_CAP_DESKTOP_ACT, false, false, false },
    { "sys.win.move_workspace",ROSIE_CAP_DESKTOP_ACT, false, false, false },
    { "sys.win.fullscreen",    ROSIE_CAP_DESKTOP_ACT, false, false, false },
    /* Telemetry & Health */
    { "sys.health",            ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.gpu",               ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.disk",              ROSIE_CAP_OS_READ,     false, false, true  },
    { "sys.top",               ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.ports",             ROSIE_CAP_OS_READ,     false, false, false },
    /* Processes */
    { "sys.proc.list",         ROSIE_CAP_OS_READ,     false, true,  false },
    { "sys.proc.kill",         ROSIE_CAP_OS_EXEC,     true,  false, false },
    { "sys.proc.force_kill",   ROSIE_CAP_OS_EXEC,     true,  false, false },
    /* Services */
    { "sys.svc.status",        ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.svc.list",          ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.svc.start",         ROSIE_CAP_OS_EXEC,     true,  false, false },
    { "sys.svc.stop",          ROSIE_CAP_OS_EXEC,     true,  false, false },
    { "sys.svc.restart",       ROSIE_CAP_OS_EXEC,     true,  false, false },
    { "sys.svc.logs",          ROSIE_CAP_OS_READ,     false, false, false },
    /* Clipboard & Files */
    { "sys.clip.read",         ROSIE_CAP_OS_READ,     false, false, false },
    { "sys.clip.write",        ROSIE_CAP_DESKTOP_ACT, false, true,  true  },
    { "sys.clip.clear",        ROSIE_CAP_DESKTOP_ACT, true,  false, false },
    { "sys.fs.find",           ROSIE_CAP_OS_READ,     false, true,  true  },
    /* Notifications, DND & Timers */
    { "sys.notify",            ROSIE_CAP_DESKTOP_ACT, false, true,  false },
    { "sys.dnd",               ROSIE_CAP_DESKTOP_ACT, false, false, false },
    { "sys.timer",             ROSIE_CAP_DESKTOP_ACT, false, true,  false },
};

static const RosieOsVerbSpec *find_verb_spec(const char *verb) {
    if (!verb || !*verb) return NULL;
    char prefixed[64];
    if (strncmp(verb, "sys.", 4u) != 0) {
        snprintf(prefixed, sizeof(prefixed), "sys.%.58s", verb);
        verb = prefixed;
    }
    /* Universal natural telemetry & service aliases (prevents LLM verb-name guesses from failing!) */
    if (rosie_str_ieq(verb, "sys.vram") || rosie_str_ieq(verb, "sys.gpu.vram") ||
        rosie_str_ieq(verb, "sys.gpu.status") || rosie_str_ieq(verb, "sys.gpu_vram") ||
        rosie_str_ieq(verb, "sys.gpu.memory") || rosie_str_ieq(verb, "sys.gpu.info")) {
        verb = "sys.gpu";
    } else if (rosie_str_ieq(verb, "sys.ram") || rosie_str_ieq(verb, "sys.memory") ||
               rosie_str_ieq(verb, "sys.mem") || rosie_str_ieq(verb, "sys.cpu") ||
               rosie_str_ieq(verb, "sys.status")) {
        verb = "sys.health";
    } else if (rosie_str_ieq(verb, "sys.service.status") || rosie_str_ieq(verb, "sys.services.status")) {
        verb = "sys.svc.status";
    } else if (rosie_str_ieq(verb, "sys.service.list") || rosie_str_ieq(verb, "sys.services.list")) {
        verb = "sys.svc.list";
    } else if (rosie_str_ieq(verb, "sys.service.logs")) {
        verb = "sys.svc.logs";
    }
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_os_verbs); i++) {
        if (rosie_str_ieq(verb, k_os_verbs[i].verb)) return &k_os_verbs[i];
    }
    return NULL;
}

bool rosie_os_ctrl_is_valid_verb(const char *verb) {
    return find_verb_spec(verb) != NULL;
}

bool rosie_os_ctrl_requires_tier2(const char *verb, const char *arg1) {
    const RosieOsVerbSpec *sp = find_verb_spec(verb);
    if (!sp) return true;
    if (sp->always_tier2) return true;
    if (rosie_str_ieq(verb, "sys.net.wifi") && arg1 && rosie_str_ieq(arg1, "off")) return true;
    if (rosie_str_ieq(verb, "sys.bt.power") && arg1 && rosie_str_ieq(arg1, "off")) return true;
    return false;
}

bool rosie_os_ctrl_is_protected_process(const char *proc_name) {
    if (!proc_name || !*proc_name) return true;
    static const char *const k_prot[] = {
        "init", "systemd", "launchd", "kthreadd", "sshd", "dbus-daemon", "dbus-broker",
        "login", "agetty", "polkitd", "udevd", "systemd-udevd", "systemd-journald",
        "systemd-logind", "hyprland", "sway", "niri", "kwin_wayland", "kwin_x11",
        "gnome-shell", "mutter", "xorg", "xwayland", "pipewire", "wireplumber",
        "windowserver", "rosie", "rosie.exe",
        "system", "smss.exe", "csrss.exe", "wininit.exe", "winlogon.exe",
        "services.exe", "lsass.exe", "svchost.exe", "dwm.exe", "explorer.exe", "ntoskrnl.exe"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_prot); i++) {
        if (rosie_str_ieq(proc_name, k_prot[i])) return true;
    }
    return false;
}

bool rosie_os_ctrl_arg_is_safe(const char *arg, bool allow_spaces, bool allow_path_chars) {
    if (!arg || !*arg) return true;
    size_t len = strlen(arg);
    if (len > 512u) return false;
    if (strstr(arg, "..") != NULL) return false;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)arg[i];
        if (c < 0x20u || c == 0x7fu) return false;
        if (!allow_spaces && c == ' ') return false;
        if (c == ';' || c == '|' || c == '&' || c == '`' || c == '$' ||
            c == '<' || c == '>' || c == '\n' || c == '\r') {
            return false;
        }
        if (!allow_path_chars && (c == '\\' || c == '\'' || c == '"')) return false;
    }
    return true;
}

/* ---------- 2. Pure-C17 Bounded Recursive File Search (All OSes) ---------- */

typedef struct {
    const char *needle_low;
    RosieStr   *sb;
    size_t      matches;
    size_t      visited;
} OsFindCtx;

static bool os_find_skip_dir(const char *name) {
    if (!name || !*name) return true;
    if (name[0] == '.') return true;
    return rosie_str_ieq(name, "node_modules") || rosie_str_ieq(name, "target") ||
           rosie_str_ieq(name, "build") || rosie_str_ieq(name, "__pycache__") ||
           rosie_str_ieq(name, "AppData") || rosie_str_ieq(name, "Library");
}

static bool os_str_contains_low(const char *hay, const char *needle_low) {
    if (!hay || !needle_low || !*needle_low) return false;
    char *hl = rosie_utf8_tolower(hay);
    bool ok = (hl && strstr(hl, needle_low) != NULL);
    free(hl);
    return ok;
}

static void os_find_walk(const char *dir, int depth, OsFindCtx *fc) {
    if (!dir || !*dir || depth > 5 || fc->matches >= 20u || fc->visited >= 4000u) return;
#ifdef _WIN32
    char pat[600];
    snprintf(pat, sizeof(pat), "%s\\*", dir);
    wchar_t wpat[600];
    if (MultiByteToWideChar(CP_UTF8, 0, pat, -1, wpat, 600) <= 0) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wpat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fc->matches >= 20u || fc->visited >= 4000u) break;
        char name[260] = "";
        if (WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof(name), NULL, NULL) <= 0) continue;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        fc->visited++;
        bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u;
        bool is_rep = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u;
        if (is_rep) continue;
        char full[640];
        snprintf(full, sizeof(full), "%s\\%s", dir, name);
        if (os_str_contains_low(name, fc->needle_low)) {
            rosie_str_append_fmt(fc->sb, "%s%s\n", full, is_dir ? "\\" : "");
            fc->matches++;
        }
        if (is_dir && !os_find_skip_dir(name)) os_find_walk(full, depth + 1, fc);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (fc->matches >= 20u || fc->visited >= 4000u) break;
        const char *name = de->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        fc->visited++;
        char full[640];
        snprintf(full, sizeof(full), "%s/%s", dir, name);
        struct stat st;
        if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if (os_str_contains_low(name, fc->needle_low)) {
            rosie_str_append_fmt(fc->sb, "%s%s\n", full, is_dir ? "/" : "");
            fc->matches++;
        }
        if (is_dir && !os_find_skip_dir(name)) os_find_walk(full, depth + 1, fc);
    }
    closedir(dp);
#endif
}

size_t rosie_os_ctrl_find_files(const char *root_dir,
                                const char *query,
                                char *out,
                                size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!root_dir || !*root_dir || !query || !*query) return 0u;
    char *nlow = rosie_utf8_tolower(query);
    if (!nlow || !*nlow) { free(nlow); return 0u; }

    RosieStr sb;
    rosie_str_init(&sb, 1024u);
    OsFindCtx fc = { .needle_low = nlow, .sb = &sb, .matches = 0u, .visited = 0u };
    os_find_walk(root_dir, 0, &fc);
    free(nlow);
    rosie_strlcpy(out, sb.data ? sb.data : "", out_cap);
    rosie_str_clear(&sb);
    return fc.matches;
}

/* ---------- 3. Safe Direct-Exec Subprocess Helper (ZERO sh -c!) ---------- */

#ifndef _WIN32
static bool ctrl_probe_exe(const char *exe) {
    const RosieOsActionsHost *nh = rosie_os_actions_native_host();
    return (nh && nh->probe_exe && exe && *exe) ? nh->probe_exe(NULL, exe) : false;
}
#endif

static bool ctrl_run_argv(const char *const *argv, int timeout_ms,
                          int *exit_code_out, char *stdout_out, size_t stdout_cap) {
    const RosieOsActionsHost *nh = rosie_os_actions_native_host();
    if (!nh || !nh->spawn_argv || !argv || !argv[0]) return false;
    return nh->spawn_argv(NULL, NULL, argv, true, timeout_ms > 0 ? timeout_ms : 3000,
                          exit_code_out, stdout_out, stdout_cap);
}

#ifndef _WIN32
static bool ctrl_pipe_stdin_argv(const char *const *argv, const char *input_str, int timeout_ms) {
    (void)timeout_ms;
    if (!argv || !argv[0]) return false;
    int pfd[2] = { -1, -1 };
    if (pipe2(pfd, O_CLOEXEC) != 0) return false;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return false; }
    if (pid == 0) {
        (void)dup2(pfd[0], STDIN_FILENO);
        int dn = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (dn >= 0) { (void)dup2(dn, STDOUT_FILENO); (void)dup2(dn, STDERR_FILENO); close(dn); }
        close(pfd[0]); close(pfd[1]);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(pfd[0]);
    if (input_str && *input_str) {
        size_t len = strlen(input_str), off = 0u;
        while (off < len) {
            ssize_t nw = write(pfd[1], input_str + off, len - off);
            if (nw > 0) off += (size_t)nw;
            else if (nw < 0 && errno == EINTR) continue;
            else break;
        }
    }
    close(pfd[1]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}
#endif

/* =========================================================================
 * 4A. UNIVERSAL LINUX DRIVER (Direct Kernel C + Auto-Probed DE/Audio/Net/Svc)
 * ========================================================================= */
#if !defined(_WIN32) && !defined(__APPLE__)

static bool lx_read_small_file(const char *path, char *out, size_t cap) {
    if (!path || !out || cap == 0u) return false;
    out[0] = '\0';
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t nr = read(fd, out, cap - 1u);
    close(fd);
    if (nr <= 0) return false;
    out[nr] = '\0';
    rosie_str_trim_inplace(out);
    return true;
}

static bool lx_read_cpu_times(uint64_t *idle_out, uint64_t *total_out) {
    char buf[512];
    if (!lx_read_small_file("/proc/stat", buf, sizeof(buf))) return false;
    unsigned long long u=0, ni=0, sy=0, id=0, io=0, irq=0, sirq=0, st=0;
    if (sscanf(buf, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
               &u, &ni, &sy, &id, &io, &irq, &sirq, &st) < 4) return false;
    *idle_out  = (uint64_t)(id + io);
    *total_out = (uint64_t)(u + ni + sy + id + io + irq + sirq + st);
    return true;
}

typedef struct {
    int      pid;
    uint64_t rss_kb;
    char     comm[64];
} LxProcEntry;

static int lx_proc_cmp_rss_desc(const void *a, const void *b) {
    const LxProcEntry *pa = (const LxProcEntry *)a;
    const LxProcEntry *pb = (const LxProcEntry *)b;
    if (pb->rss_kb > pa->rss_kb) return 1;
    if (pb->rss_kb < pa->rss_kb) return -1;
    return 0;
}

static size_t lx_scan_procs(LxProcEntry *out, size_t max_out, const char *filter_opt, size_t *total_matched_out) {
    if (total_matched_out) *total_matched_out = 0u;
    if (!out || max_out == 0u) return 0u;
    DIR *dp = opendir("/proc");
    if (!dp) return 0u;
    char *flow = (filter_opt && *filter_opt) ? rosie_utf8_tolower(filter_opt) : NULL;
    size_t n = 0u;
    size_t total = 0u;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        int pid = atoi(de->d_name);
        if (pid <= 0) continue;
        char cpath[64], spath[64], comm[64] = "", sbuf[1024] = "";
        snprintf(cpath, sizeof(cpath), "/proc/%d/comm", pid);
        if (!lx_read_small_file(cpath, comm, sizeof(comm)) || !comm[0]) continue;
        if (flow && !os_str_contains_low(comm, flow)) continue;
        uint64_t rss = 0u;
        snprintf(spath, sizeof(spath), "/proc/%d/status", pid);
        if (lx_read_small_file(spath, sbuf, sizeof(sbuf))) {
            const char *vp = strstr(sbuf, "VmRSS:");
            if (vp) {
                unsigned long long kb = 0u;
                if (sscanf(vp + 6, "%llu", &kb) == 1) rss = (uint64_t)kb;
            }
        }
        total++;
        if (n < max_out) {
            out[n].pid    = pid;
            out[n].rss_kb = rss;
            rosie_strlcpy(out[n].comm, comm, sizeof(out[n].comm));
            n++;
        } else {
            /* Keep true top-K highest-RSS processes across ALL PIDs on the host */
            size_t min_idx = 0u;
            for (size_t k = 1u; k < n; k++) {
                if (out[k].rss_kb < out[min_idx].rss_kb) min_idx = k;
            }
            if (rss > out[min_idx].rss_kb) {
                out[min_idx].pid    = pid;
                out[min_idx].rss_kb = rss;
                rosie_strlcpy(out[min_idx].comm, comm, sizeof(out[min_idx].comm));
            }
        }
    }
    closedir(dp);
    free(flow);
    if (n > 1u) qsort(out, n, sizeof(out[0]), lx_proc_cmp_rss_desc);
    if (total_matched_out) *total_matched_out = total;
    return n;
}

static bool lx_proc_uid(int pid, uid_t *uid_out) {
    char spath[64], sbuf[1024];
    snprintf(spath, sizeof(spath), "/proc/%d/status", pid);
    if (!lx_read_small_file(spath, sbuf, sizeof(sbuf))) return false;
    const char *up = strstr(sbuf, "Uid:");
    if (!up) return false;
    unsigned int ruid = 0u;
    if (sscanf(up + 4, "%u", &ruid) != 1) return false;
    *uid_out = (uid_t)ruid;
    return true;
}

static uint32_t lx_probe_env(void *ctx, RosieOsEnvInfo *out) {
    (void)ctx;
    memset(out, 0, sizeof(*out));
    rosie_strlcpy(out->os_name, "linux", sizeof(out->os_name));
    uint32_t caps = ROSIE_OSCAP_TELEMETRY | ROSIE_OSCAP_PROCESS | ROSIE_OSCAP_FILES_SEARCH | ROSIE_OSCAP_POWER;

    if (ctrl_probe_exe("wpctl"))      { rosie_strlcpy(out->audio_backend, "wpctl", sizeof(out->audio_backend)); caps |= ROSIE_OSCAP_AUDIO; }
    else if (ctrl_probe_exe("pactl")) { rosie_strlcpy(out->audio_backend, "pactl", sizeof(out->audio_backend)); caps |= ROSIE_OSCAP_AUDIO; }
    else if (ctrl_probe_exe("amixer")){ rosie_strlcpy(out->audio_backend, "amixer", sizeof(out->audio_backend)); caps |= ROSIE_OSCAP_AUDIO; }

    if (ctrl_probe_exe("brightnessctl") || ctrl_probe_exe("ddcutil") || ctrl_probe_exe("hyprctl") ||
        ctrl_probe_exe("swaymsg") || ctrl_probe_exe("xrandr")) {
        caps |= ROSIE_OSCAP_DISPLAY;
    }

    if (ctrl_probe_exe("nmcli"))      { rosie_strlcpy(out->net_backend, "nmcli", sizeof(out->net_backend)); caps |= ROSIE_OSCAP_NETWORK; }
    else if (ctrl_probe_exe("iwctl")) { rosie_strlcpy(out->net_backend, "iwctl", sizeof(out->net_backend)); caps |= ROSIE_OSCAP_NETWORK; }
    else if (ctrl_probe_exe("ip"))    { rosie_strlcpy(out->net_backend, "ip", sizeof(out->net_backend)); caps |= ROSIE_OSCAP_NETWORK; }

    if (ctrl_probe_exe("bluetoothctl")) caps |= ROSIE_OSCAP_BLUETOOTH;

    if (getenv("HYPRLAND_INSTANCE_SIGNATURE") || ctrl_probe_exe("hyprctl")) {
        rosie_strlcpy(out->desktop_env, "hyprland", sizeof(out->desktop_env));
        caps |= ROSIE_OSCAP_WINDOWS;
    } else if (getenv("SWAYSOCK") || ctrl_probe_exe("swaymsg")) {
        rosie_strlcpy(out->desktop_env, "sway", sizeof(out->desktop_env));
        caps |= ROSIE_OSCAP_WINDOWS;
    } else if (getenv("NIRI_SOCKET") || ctrl_probe_exe("niri")) {
        rosie_strlcpy(out->desktop_env, "niri", sizeof(out->desktop_env));
        caps |= ROSIE_OSCAP_WINDOWS;
    } else if (ctrl_probe_exe("wmctrl") || ctrl_probe_exe("xdotool")) {
        rosie_strlcpy(out->desktop_env, "x11", sizeof(out->desktop_env));
        caps |= ROSIE_OSCAP_WINDOWS;
    } else {
        const char *xdg_de = getenv("XDG_CURRENT_DESKTOP");
        rosie_strlcpy(out->desktop_env, (xdg_de && *xdg_de) ? xdg_de : "generic", sizeof(out->desktop_env));
    }

    if (ctrl_probe_exe("systemctl"))       { rosie_strlcpy(out->svc_backend, "systemd", sizeof(out->svc_backend)); caps |= ROSIE_OSCAP_SERVICES; }
    else if (ctrl_probe_exe("rc-service")) { rosie_strlcpy(out->svc_backend, "openrc", sizeof(out->svc_backend)); caps |= ROSIE_OSCAP_SERVICES; }

    if (ctrl_probe_exe("wl-paste") || ctrl_probe_exe("xclip") || ctrl_probe_exe("xsel")) {
        caps |= ROSIE_OSCAP_CLIPBOARD;
    }
    if (ctrl_probe_exe("notify-send") || ctrl_probe_exe("gdbus") || ctrl_probe_exe("swaync-client") ||
        ctrl_probe_exe("makoctl") || ctrl_probe_exe("dunstctl")) {
        caps |= ROSIE_OSCAP_NOTIFY_DND;
    }
    out->caps = caps;
    return caps;
}

typedef struct {
    uint32_t seconds;
    char     label[128];
} LxTimerArgs;

static void *lx_timer_bg_thread(void *ud) {
    LxTimerArgs *ta = (LxTimerArgs *)ud;
    if (!ta) return NULL;
    struct timespec ts = { .tv_sec = (time_t)ta->seconds, .tv_nsec = 0 };
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR) {}
    if (ctrl_probe_exe("notify-send")) {
        const char *argv[] = { "notify-send", "-u", "normal", "Rosie Timer", ta->label, NULL };
        (void)ctrl_run_argv(argv, 2000, NULL, NULL, 0u);
    } else if (ctrl_probe_exe("gdbus")) {
        const char *argv[] = {
            "gdbus", "call", "--session",
            "--dest", "org.freedesktop.Notifications",
            "--object-path", "/org/freedesktop/Notifications",
            "--method", "org.freedesktop.Notifications.Notify",
            "Rosie", "0", "", "Rosie Timer", ta->label, "[]", "{}", "5000", NULL
        };
        (void)ctrl_run_argv(argv, 2000, NULL, NULL, 0u);
    }
    free(ta);
    return NULL;
}

static bool lx_exec_verb(void *ctx,
                         const RosieOsEnvInfo *env,
                         const char *verb,
                         const char *arg1,
                         const char *arg2,
                         RosieOsCtrlResult *res) {
    (void)ctx;
    int ec = -1;
    char out[2048] = "";

    /* --- 1. AUDIO --- */
    if (rosie_str_ieq(verb, "sys.audio.status") ||
        (rosie_str_ieq(verb, "sys.audio.volume") && (!arg1[0] || rosie_str_ieq(arg1, "get")))) {
        if (rosie_str_ieq(env->audio_backend, "wpctl")) {
            rosie_strlcpy(res->backend, "pipewire-wpctl", sizeof(res->backend));
            const char *argv[] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_str_trim_inplace(out);
                double vf = 0.0;
                bool muted = (strstr(out, "MUTED") != NULL);
                const char *vp = strstr(out, "Volume:");
                if (vp) vf = strtod(vp + 7, NULL);
                int pct = (int)lrint(vf * 100.0);
                snprintf(res->summary, sizeof(res->summary), "Volume is %d%%%s.", pct, muted ? " (muted)" : "");
                rosie_strlcpy(res->data, out, sizeof(res->data));
                res->ok = true;
                return true;
            }
        } else if (rosie_str_ieq(env->audio_backend, "pactl")) {
            rosie_strlcpy(res->backend, "pulse-pactl", sizeof(res->backend));
            const char *argv[] = { "pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_str_trim_inplace(out);
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Audio: %.120s", out);
                res->ok = true;
                return true;
            }
        }
        res->needs_vision_fallback = true;
        rosie_strlcpy(res->error, "no audio control backend available", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.audio.volume")) {
        char norm[32] = "";
        bool is_rel = (arg1[0] == '+' || arg1[0] == '-');
        int val = atoi(is_rel ? arg1 + 1 : arg1);
        if (val < 0) val = 0;
        if (val > 150) val = 150;
        if (rosie_str_ieq(env->audio_backend, "wpctl")) {
            rosie_strlcpy(res->backend, "pipewire-wpctl", sizeof(res->backend));
            if (is_rel) snprintf(norm, sizeof(norm), "%d%%%c", val, arg1[0]);
            else        snprintf(norm, sizeof(norm), "%d%%", val);
            const char *argv[] = { "wpctl", "set-volume", "-l", "1.5", "@DEFAULT_AUDIO_SINK@", norm, NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                if (is_rel) snprintf(res->summary, sizeof(res->summary), "Adjusted volume by %s.", arg1);
                else        snprintf(res->summary, sizeof(res->summary), "Set volume to %d%%.", val);
                res->ok = true;
                return true;
            }
        } else if (rosie_str_ieq(env->audio_backend, "pactl")) {
            rosie_strlcpy(res->backend, "pulse-pactl", sizeof(res->backend));
            if (is_rel) snprintf(norm, sizeof(norm), "%c%d%%", arg1[0], val);
            else        snprintf(norm, sizeof(norm), "%d%%", val);
            const char *argv[] = { "pactl", "set-sink-volume", "@DEFAULT_SINK@", norm, NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Volume set to %s.", norm);
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "failed setting volume", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.audio.mute") || rosie_str_ieq(verb, "sys.audio.mic_mute")) {
        bool is_mic = rosie_str_ieq(verb, "sys.audio.mic_mute");
        const char *mode = (!arg1[0] || rosie_str_ieq(arg1, "toggle")) ? "toggle"
                         : (rosie_str_ieq(arg1, "on") || rosie_str_ieq(arg1, "1")) ? "1" : "0";
        if (rosie_str_ieq(env->audio_backend, "wpctl")) {
            rosie_strlcpy(res->backend, "pipewire-wpctl", sizeof(res->backend));
            const char *tgt = is_mic ? "@DEFAULT_AUDIO_SOURCE@" : "@DEFAULT_AUDIO_SINK@";
            const char *argv[] = { "wpctl", "set-mute", tgt, mode, NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "%s mute updated (%s).",
                         is_mic ? "Microphone" : "Audio", arg1[0] ? arg1 : "toggle");
                res->ok = true;
                return true;
            }
        } else if (rosie_str_ieq(env->audio_backend, "pactl")) {
            rosie_strlcpy(res->backend, "pulse-pactl", sizeof(res->backend));
            const char *argv[] = { "pactl", is_mic ? "set-source-mute" : "set-sink-mute",
                                   is_mic ? "@DEFAULT_SOURCE@" : "@DEFAULT_SINK@", mode, NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "%s mute updated.", is_mic ? "Microphone" : "Audio");
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "failed toggling mute", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.audio.sinks")) {
        if (ctrl_probe_exe("pactl")) {
            rosie_strlcpy(res->backend, "pulse-pactl", sizeof(res->backend));
            const char *argv[] = { "pactl", "list", "short", "sinks", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Listed audio output devices.");
                res->ok = true;
                return true;
            }
        } else if (ctrl_probe_exe("wpctl")) {
            rosie_strlcpy(res->backend, "pipewire-wpctl", sizeof(res->backend));
            const char *argv[] = { "wpctl", "status", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Listed PipeWire audio devices.");
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "cannot enumerate audio sinks", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.audio.set_sink")) {
        if (!arg1[0]) { rosie_strlcpy(res->error, "missing sink id or name", sizeof(res->error)); return false; }
        if (ctrl_probe_exe("pactl")) {
            rosie_strlcpy(res->backend, "pulse-pactl", sizeof(res->backend));
            const char *list_argv[] = { "pactl", "list", "short", "sinks", NULL };
            char chosen[160] = "";
            if (ctrl_run_argv(list_argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                char *qlow = rosie_utf8_tolower(arg1);
                char *sv = NULL;
                for (char *ln = strtok_r(out, "\n", &sv); ln; ln = strtok_r(NULL, "\n", &sv)) {
                    if (qlow && os_str_contains_low(ln, qlow)) {
                        char id_s[32] = "", nm_s[160] = "";
                        if (sscanf(ln, "%31s %159s", id_s, nm_s) == 2) {
                            rosie_strlcpy(chosen, nm_s, sizeof(chosen));
                            break;
                        }
                    }
                }
                free(qlow);
            }
            const char *target = chosen[0] ? chosen : arg1;
            const char *set_argv[] = { "pactl", "set-default-sink", target, NULL };
            if (ctrl_run_argv(set_argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Switched audio output to %s.", target);
                res->ok = true;
                return true;
            }
        } else if (ctrl_probe_exe("wpctl")) {
            rosie_strlcpy(res->backend, "pipewire-wpctl", sizeof(res->backend));
            const char *argv[] = { "wpctl", "set-default", arg1, NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Switched audio output to %s.", arg1);
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "failed switching audio output", sizeof(res->error));
        return false;
    }

    /* --- 2. DISPLAY --- */
    if (rosie_str_ieq(verb, "sys.display.brightness")) {
        if (ctrl_probe_exe("brightnessctl")) {
            rosie_strlcpy(res->backend, "brightnessctl", sizeof(res->backend));
            if (!arg1[0] || rosie_str_ieq(arg1, "get")) {
                /* Restrict strictly to `-c backlight` so desktop NIC/keyboard LEDs are never selected! */
                const char *argv[] = { "brightnessctl", "-c", "backlight", "-m", "info", NULL };
                if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0 && out[0] &&
                    strstr(out, ",backlight,") != NULL) {
                    rosie_str_trim_inplace(out);
                    rosie_strlcpy(res->data, out, sizeof(res->data));
                    snprintf(res->summary, sizeof(res->summary), "Display brightness: %.96s", out);
                    res->ok = true;
                    return true;
                }
            } else {
                char barg[32] = "";
                bool rel = (arg1[0] == '+' || arg1[0] == '-');
                int v = atoi(rel ? arg1 + 1 : arg1);
                if (v < 1) v = 1;
                if (v > 100) v = 100;
                if (rel) snprintf(barg, sizeof(barg), "%d%%%c", v, arg1[0]);
                else     snprintf(barg, sizeof(barg), "%d%%", v);
                const char *argv[] = { "brightnessctl", "-c", "backlight", "set", barg, NULL };
                if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                    snprintf(res->summary, sizeof(res->summary), "Updated brightness (%s).", barg);
                    res->ok = true;
                    return true;
                }
            }
        }
        if (ctrl_probe_exe("ddcutil")) {
            rosie_strlcpy(res->backend, "ddcutil", sizeof(res->backend));
            if (!arg1[0] || rosie_str_ieq(arg1, "get")) {
                const char *argv[] = { "ddcutil", "getvcp", "10", "--brief", NULL };
                if (ctrl_run_argv(argv, 3500, &ec, out, sizeof(out)) && ec == 0 && out[0]) {
                    rosie_str_trim_inplace(out);
                    rosie_strlcpy(res->data, out, sizeof(res->data));
                    snprintf(res->summary, sizeof(res->summary), "Monitor DDC brightness: %.96s", out);
                    res->ok = true;
                    return true;
                }
            } else {
                int v = atoi((arg1[0] == '+' || arg1[0] == '-') ? arg1 + 1 : arg1);
                if (v < 0) v = 0;
                if (v > 100) v = 100;
                char vbuf[16];
                snprintf(vbuf, sizeof(vbuf), "%d", v);
                const char *op_s = (arg1[0] == '+') ? "+" : (arg1[0] == '-') ? "-" : NULL;
                const char *argv[6];
                argv[0] = "ddcutil"; argv[1] = "setvcp"; argv[2] = "10";
                if (op_s) { argv[3] = op_s; argv[4] = vbuf; argv[5] = NULL; }
                else      { argv[3] = vbuf; argv[4] = NULL; }
                if (ctrl_run_argv(argv, 3500, &ec, out, sizeof(out)) && ec == 0) {
                    snprintf(res->summary, sizeof(res->summary), "Updated monitor brightness (%s).", arg1);
                    res->ok = true;
                    return true;
                }
            }
        }
        res->needs_vision_fallback = true;
        rosie_strlcpy(res->error, "no software backlight or DDC/CI monitor control detected", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.display.list")) {
        if (rosie_str_ieq(env->desktop_env, "hyprland") && ctrl_probe_exe("hyprctl")) {
            rosie_strlcpy(res->backend, "hyprland", sizeof(res->backend));
            const char *argv[] = { "hyprctl", "monitors", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Listed active monitors.");
                res->ok = true;
                return true;
            }
        } else if (ctrl_probe_exe("xrandr")) {
            rosie_strlcpy(res->backend, "xrandr", sizeof(res->backend));
            const char *argv[] = { "xrandr", "--listmonitors", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Listed active monitors.");
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "cannot list displays on this environment", sizeof(res->error));
        return false;
    }

    /* --- 3. NETWORK & BLUETOOTH --- */
    if (rosie_str_ieq(verb, "sys.net.status") || rosie_str_ieq(verb, "sys.net.ip")) {
        if (rosie_str_ieq(verb, "sys.net.ip") || !ctrl_probe_exe("nmcli")) {
            rosie_strlcpy(res->backend, "ip", sizeof(res->backend));
            const char *argv[] = { "ip", "-br", "addr", "show", "up", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_str_trim_inplace(out);
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Active interfaces retrieved.");
                res->ok = true;
                return true;
            }
        }
        if (ctrl_probe_exe("nmcli")) {
            rosie_strlcpy(res->backend, "nmcli", sizeof(res->backend));
            const char *argv[] = { "nmcli", "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "dev", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_str_trim_inplace(out);
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Network status retrieved.");
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "network status unavailable", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.net.wifi")) {
        if (!ctrl_probe_exe("nmcli")) {
            rosie_strlcpy(res->error, "NetworkManager (nmcli) not installed", sizeof(res->error));
            return false;
        }
        rosie_strlcpy(res->backend, "nmcli", sizeof(res->backend));
        const char *sub = arg1[0] ? arg1 : "status";
        if (rosie_str_ieq(sub, "status")) {
            const char *argv[] = { "nmcli", "radio", "wifi", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_str_trim_inplace(out);
                snprintf(res->summary, sizeof(res->summary), "Wi-Fi radio is %.64s.", out);
                rosie_strlcpy(res->data, out, sizeof(res->data));
                res->ok = true;
                return true;
            }
        } else if (rosie_str_ieq(sub, "on") || rosie_str_ieq(sub, "off")) {
            const char *argv[] = { "nmcli", "radio", "wifi", rosie_str_ieq(sub, "on") ? "on" : "off", NULL };
            if (ctrl_run_argv(argv, 3000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Turned Wi-Fi %s.", sub);
                res->ok = true;
                return true;
            }
        } else if (rosie_str_ieq(sub, "list")) {
            const char *argv[] = { "nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "dev", "wifi", "list", NULL };
            if (ctrl_run_argv(argv, 4000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Listed nearby Wi-Fi networks.");
                res->ok = true;
                return true;
            }
        } else if (rosie_str_ieq(sub, "connect") && arg2[0]) {
            const char *argv[] = { "nmcli", "dev", "wifi", "connect", arg2, NULL };
            if (ctrl_run_argv(argv, 8000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Connected to Wi-Fi %s.", arg2);
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, out[0] ? out : "wifi command failed", sizeof(res->error));
        return false;
    }

    if (strncmp(verb, "sys.bt.", 7) == 0) {
        if (!ctrl_probe_exe("bluetoothctl")) {
            rosie_strlcpy(res->error, "bluetoothctl not available", sizeof(res->error));
            return false;
        }
        rosie_strlcpy(res->backend, "bluez-bluetoothctl", sizeof(res->backend));
        if (rosie_str_ieq(verb, "sys.bt.status")) {
            const char *argv[] = { "bluetoothctl", "show", NULL };
            if (ctrl_run_argv(argv, 2500, &ec, out, sizeof(out)) && ec == 0) {
                bool pwr = (strstr(out, "Powered: yes") != NULL);
                snprintf(res->summary, sizeof(res->summary), "Bluetooth is %s.", pwr ? "on" : "off");
                rosie_strlcpy(res->data, out, sizeof(res->data));
                res->ok = true;
                return true;
            }
        } else if (rosie_str_ieq(verb, "sys.bt.power")) {
            const char *st = rosie_str_ieq(arg1, "off") ? "off" : "on";
            const char *argv[] = { "bluetoothctl", "power", st, NULL };
            if (ctrl_run_argv(argv, 3000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Turned Bluetooth %s.", st);
                res->ok = true;
                return true;
            }
        } else if (rosie_str_ieq(verb, "sys.bt.devices")) {
            const char *argv[] = { "bluetoothctl", "devices", NULL };
            if (ctrl_run_argv(argv, 2500, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), out[0] ? "Listed Bluetooth devices." : "No paired Bluetooth devices.");
                res->ok = true;
                return true;
            }
        } else if ((rosie_str_ieq(verb, "sys.bt.connect") || rosie_str_ieq(verb, "sys.bt.disconnect")) && arg1[0]) {
            /* Resolve friendly name -> MAC via `bluetoothctl devices` when arg1 isn't a MAC address */
            char mac[32] = "";
            if (strlen(arg1) == 17u && arg1[2] == ':' && arg1[5] == ':') {
                rosie_strlcpy(mac, arg1, sizeof(mac));
            } else {
                const char *largv[] = { "bluetoothctl", "devices", NULL };
                if (ctrl_run_argv(largv, 2500, &ec, out, sizeof(out)) && ec == 0) {
                    char *qlow = rosie_utf8_tolower(arg1);
                    char *sv = NULL;
                    for (char *ln = strtok_r(out, "\n", &sv); ln; ln = strtok_r(NULL, "\n", &sv)) {
                        if (qlow && os_str_contains_low(ln, qlow)) {
                            char dm[32] = "";
                            if (sscanf(ln, "Device %31s", dm) == 1) { rosie_strlcpy(mac, dm, sizeof(mac)); break; }
                        }
                    }
                    free(qlow);
                }
            }
            if (!mac[0]) { rosie_strlcpy(res->error, "Bluetooth device not found", sizeof(res->error)); return false; }
            bool conn = rosie_str_ieq(verb, "sys.bt.connect");
            const char *argv[] = { "bluetoothctl", conn ? "connect" : "disconnect", mac, NULL };
            if (ctrl_run_argv(argv, 6000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "%s %s.", conn ? "Connected" : "Disconnected", arg1);
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, out[0] ? out : "bluetooth command failed", sizeof(res->error));
        return false;
    }

    /* --- 4. POWER & SESSION --- */
    if (rosie_str_ieq(verb, "sys.power.battery")) {
        rosie_strlcpy(res->backend, "sysfs-power_supply", sizeof(res->backend));
        DIR *dp = opendir("/sys/class/power_supply");
        bool found = false;
        if (dp) {
            struct dirent *de;
            while ((de = readdir(dp)) != NULL) {
                if (strncmp(de->d_name, "BAT", 3) != 0) continue;
                char cp[320], sp[320], cap_s[32] = "", st_s[32] = "";
                snprintf(cp, sizeof(cp), "/sys/class/power_supply/%.240s/capacity", de->d_name);
                snprintf(sp, sizeof(sp), "/sys/class/power_supply/%.240s/status", de->d_name);
                if (lx_read_small_file(cp, cap_s, sizeof(cap_s))) {
                    (void)lx_read_small_file(sp, st_s, sizeof(st_s));
                    snprintf(res->summary, sizeof(res->summary), "Battery is at %s%% (%s).",
                             cap_s, st_s[0] ? st_s : "unknown");
                    snprintf(res->data, sizeof(res->data), "%s: %s%% %s", de->d_name, cap_s, st_s);
                    found = true;
                    break;
                }
            }
            closedir(dp);
        }
        if (!found) {
            rosie_strlcpy(res->summary, "Running on AC desktop power (no battery).", sizeof(res->summary));
            rosie_strlcpy(res->data, "AC_POWER", sizeof(res->data));
        }
        res->ok = true;
        return true;
    }

    if (rosie_str_ieq(verb, "sys.power.profile")) {
        if (!ctrl_probe_exe("powerprofilesctl")) {
            rosie_strlcpy(res->error, "powerprofilesctl not installed", sizeof(res->error));
            return false;
        }
        rosie_strlcpy(res->backend, "power-profiles-daemon", sizeof(res->backend));
        if (!arg1[0] || rosie_str_ieq(arg1, "get")) {
            const char *argv[] = { "powerprofilesctl", "get", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_str_trim_inplace(out);
                snprintf(res->summary, sizeof(res->summary), "Power profile is %.64s.", out);
                rosie_strlcpy(res->data, out, sizeof(res->data));
                res->ok = true;
                return true;
            }
        } else {
            const char *p = rosie_str_ieq(arg1, "performance") ? "performance"
                          : rosie_str_ieq(arg1, "power-saver") || rosie_str_ieq(arg1, "saver") ? "power-saver"
                          : "balanced";
            const char *argv[] = { "powerprofilesctl", "set", p, NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Switched power profile to %s.", p);
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "power profile command failed", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.power.lock") || rosie_str_ieq(verb, "sys.power.sleep") ||
        rosie_str_ieq(verb, "sys.power.reboot") || rosie_str_ieq(verb, "sys.power.shutdown")) {
        rosie_strlcpy(res->backend, "systemd-logind", sizeof(res->backend));
        if (rosie_str_ieq(verb, "sys.power.lock")) {
            const char *argv[] = { "loginctl", "lock-session", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->summary, "Locked the screen.", sizeof(res->summary));
                res->ok = true;
                return true;
            }
        } else {
            const char *act = rosie_str_ieq(verb, "sys.power.sleep") ? "suspend"
                            : rosie_str_ieq(verb, "sys.power.reboot") ? "reboot" : "poweroff";
            const char *argv[] = { "systemctl", act, NULL };
            if (ctrl_run_argv(argv, 3000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Initiated system %s.", act);
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "power action failed", sizeof(res->error));
        return false;
    }

    /* --- 5. WINDOWS & WORKSPACES --- */
    if (strncmp(verb, "sys.win.", 8) == 0) {
        if (rosie_str_ieq(env->desktop_env, "hyprland") && ctrl_probe_exe("hyprctl")) {
            rosie_strlcpy(res->backend, "hyprland", sizeof(res->backend));
            if (rosie_str_ieq(verb, "sys.win.list")) {
                const char *argv[] = { "hyprctl", "clients", NULL };
                if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                    /* Extract compact "ws:<n> <class>: <title>" lines! */
                    RosieStr sb;
                    rosie_str_init(&sb, 1024u);
                    char cur_ws[16] = "?", cur_cls[64] = "", cur_tit[96] = "";
                    size_t wcnt = 0u;
                    char *sv = NULL;
                    for (char *ln = strtok_r(out, "\n", &sv); ln; ln = strtok_r(NULL, "\n", &sv)) {
                        if (strncmp(ln, "Window ", 7) == 0) {
                            if (cur_cls[0] || cur_tit[0]) {
                                rosie_str_append_fmt(&sb, "ws %s | %s: %s\n", cur_ws, cur_cls, cur_tit);
                                wcnt++;
                            }
                            cur_ws[0] = '?'; cur_ws[1] = '\0'; cur_cls[0] = '\0'; cur_tit[0] = '\0';
                        } else if (strstr(ln, "workspace:")) {
                            int wnum = 0;
                            const char *p = strstr(ln, "workspace:");
                            if (p && sscanf(p + 10, "%d", &wnum) == 1) snprintf(cur_ws, sizeof(cur_ws), "%d", wnum);
                        } else if (strstr(ln, "\tclass: ")) {
                            rosie_strlcpy(cur_cls, strstr(ln, "\tclass: ") + 8, sizeof(cur_cls));
                        } else if (strstr(ln, "\ttitle: ")) {
                            rosie_strlcpy(cur_tit, strstr(ln, "\ttitle: ") + 8, sizeof(cur_tit));
                        }
                    }
                    if (cur_cls[0] || cur_tit[0]) {
                        rosie_str_append_fmt(&sb, "ws %s | %s: %s\n", cur_ws, cur_cls, cur_tit);
                        wcnt++;
                    }
                    rosie_strlcpy(res->data, sb.data ? sb.data : "", sizeof(res->data));
                    rosie_str_clear(&sb);
                    snprintf(res->summary, sizeof(res->summary), "Found %zu open window%s.", wcnt, wcnt == 1u ? "" : "s");
                    res->ok = true;
                    return true;
                }
            } else if (rosie_str_ieq(verb, "sys.win.focus") && arg1[0]) {
                char sel[160], lua[220];
                snprintf(sel, sizeof(sel), "class:^(?i).*%s.*$", arg1);
                snprintf(lua, sizeof(lua), "hl.dsp.focus({ window = \"class:%s\" })", arg1);
                const char *argv_lua[] = { "hyprctl", "dispatch", lua, NULL };
                const char *argv_leg[] = { "hyprctl", "dispatch", "focuswindow", sel, NULL };
                if ((ctrl_run_argv(argv_lua, 2000, &ec, out, sizeof(out)) && ec == 0 && !strstr(out, "error")) ||
                    (ctrl_run_argv(argv_leg, 2000, &ec, out, sizeof(out)) && ec == 0 && !strstr(out, "error"))) {
                    snprintf(res->summary, sizeof(res->summary), "Focused %s.", arg1);
                    res->ok = true;
                    return true;
                }
            } else if (rosie_str_ieq(verb, "sys.win.close") && arg1[0]) {
                char sel[160], lua[220];
                snprintf(sel, sizeof(sel), "class:^(?i).*%s.*$", arg1);
                snprintf(lua, sizeof(lua), "hl.dsp.close({ window = \"class:%s\" })", arg1);
                const char *argv_lua[] = { "hyprctl", "dispatch", lua, NULL };
                const char *argv_leg[] = { "hyprctl", "dispatch", "closewindow", sel, NULL };
                if ((ctrl_run_argv(argv_lua, 2000, &ec, out, sizeof(out)) && ec == 0 && !strstr(out, "error")) ||
                    (ctrl_run_argv(argv_leg, 2000, &ec, out, sizeof(out)) && ec == 0 && !strstr(out, "error"))) {
                    snprintf(res->summary, sizeof(res->summary), "Closed %s.", arg1);
                    res->ok = true;
                    return true;
                }
            } else if (rosie_str_ieq(verb, "sys.win.workspace") && arg1[0]) {
                const char *harg = rosie_str_ieq(arg1, "next") ? "+1"
                                 : (rosie_str_ieq(arg1, "prev") ? "-1" : arg1);
                char lua[96];
                int wnum = atoi(arg1);
                if (wnum > 0) snprintf(lua, sizeof(lua), "hl.dsp.focus({ workspace = %d })", wnum);
                else snprintf(lua, sizeof(lua), "hl.dsp.focus({ workspace = \"%s\" })",
                              rosie_str_ieq(arg1, "next") ? "m+1" : (rosie_str_ieq(arg1, "prev") ? "m-1" : harg));
                const char *argv_lua[] = { "hyprctl", "dispatch", lua, NULL };
                const char *argv_leg[] = { "hyprctl", "dispatch", "workspace", harg, NULL };
                if ((ctrl_run_argv(argv_lua, 2000, &ec, out, sizeof(out)) && ec == 0 && !strstr(out, "error")) ||
                    (ctrl_run_argv(argv_leg, 2000, &ec, out, sizeof(out)) && ec == 0 && !strstr(out, "error"))) {
                    snprintf(res->summary, sizeof(res->summary), "Switched to workspace %s.", arg1);
                    res->ok = true;
                    return true;
                }
            } else if (rosie_str_ieq(verb, "sys.win.move_workspace") && arg1[0]) {
                char lua[96];
                int wnum = atoi(arg1);
                if (wnum > 0) snprintf(lua, sizeof(lua), "hl.dsp.move_to_workspace(%d)", wnum);
                else snprintf(lua, sizeof(lua), "hl.dsp.move_to_workspace(\"%s\")", arg1);
                const char *argv_lua[] = { "hyprctl", "dispatch", lua, NULL };
                const char *argv_leg[] = { "hyprctl", "dispatch", "movetoworkspace", arg1, NULL };
                if ((ctrl_run_argv(argv_lua, 2000, &ec, out, sizeof(out)) && ec == 0 && !strstr(out, "error")) ||
                    (ctrl_run_argv(argv_leg, 2000, &ec, out, sizeof(out)) && ec == 0 && !strstr(out, "error"))) {
                    snprintf(res->summary, sizeof(res->summary), "Moved window to workspace %s.", arg1);
                    res->ok = true;
                    return true;
                }
            } else if (rosie_str_ieq(verb, "sys.win.fullscreen")) {
                const char *argv_lua[] = { "hyprctl", "dispatch", "hl.dsp.fullscreen(1)", NULL };
                const char *argv_leg[] = { "hyprctl", "dispatch", "fullscreen", "1", NULL };
                if ((ctrl_run_argv(argv_lua, 2000, &ec, out, sizeof(out)) && ec == 0 && !strstr(out, "error")) ||
                    (ctrl_run_argv(argv_leg, 2000, &ec, out, sizeof(out)) && ec == 0 && !strstr(out, "error"))) {
                    rosie_strlcpy(res->summary, "Toggled fullscreen.", sizeof(res->summary));
                    res->ok = true;
                    return true;
                }
            }
        } else if (rosie_str_ieq(env->desktop_env, "sway") && ctrl_probe_exe("swaymsg")) {
            rosie_strlcpy(res->backend, "sway", sizeof(res->backend));
            if (rosie_str_ieq(verb, "sys.win.workspace") && arg1[0]) {
                char cmd[64];
                snprintf(cmd, sizeof(cmd), "workspace number %d", atoi(arg1));
                const char *argv[] = { "swaymsg", cmd, NULL };
                if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                    snprintf(res->summary, sizeof(res->summary), "Switched to workspace %s.", arg1);
                    res->ok = true;
                    return true;
                }
            }
        } else if (ctrl_probe_exe("wmctrl")) {
            rosie_strlcpy(res->backend, "x11-wmctrl", sizeof(res->backend));
            if (rosie_str_ieq(verb, "sys.win.list")) {
                const char *argv[] = { "wmctrl", "-l", NULL };
                if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                    rosie_strlcpy(res->data, out, sizeof(res->data));
                    rosie_strlcpy(res->summary, "Listed open X11 windows.", sizeof(res->summary));
                    res->ok = true;
                    return true;
                }
            } else if (rosie_str_ieq(verb, "sys.win.focus") && arg1[0]) {
                const char *argv[] = { "wmctrl", "-a", arg1, NULL };
                if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                    snprintf(res->summary, sizeof(res->summary), "Focused %s.", arg1);
                    res->ok = true;
                    return true;
                }
            }
        }
        res->needs_vision_fallback = true;
        rosie_strlcpy(res->error, "window manager action unavailable on this compositor", sizeof(res->error));
        return false;
    }

    /* --- 6. SYSTEM TELEMETRY & HEALTH (100% Direct Kernel C — ZERO subprocesses!) --- */
    if (rosie_str_ieq(verb, "sys.health") || rosie_str_ieq(verb, "sys.gpu")) {
        rosie_strlcpy(res->backend, "linux-procfs-sysfs", sizeof(res->backend));
        uint64_t id1=0, tot1=0, id2=0, tot2=0;
        double cpu_pct = 0.0;
        if (lx_read_cpu_times(&id1, &tot1)) {
            struct timespec ts = { .tv_sec = 0, .tv_nsec = 55000000L };
            nanosleep(&ts, NULL);
            if (lx_read_cpu_times(&id2, &tot2) && tot2 > tot1) {
                double dtot = (double)(tot2 - tot1);
                double did  = (double)(id2 - id1);
                cpu_pct = 100.0 * (1.0 - did / dtot);
                if (cpu_pct < 0.0) cpu_pct = 0.0;
                if (cpu_pct > 100.0) cpu_pct = 100.0;
            }
        }
        uint64_t mem_tot_kb = 0u, mem_avail_kb = 0u;
        char mbuf[2048];
        if (lx_read_small_file("/proc/meminfo", mbuf, sizeof(mbuf))) {
            const char *mt = strstr(mbuf, "MemTotal:");
            const char *ma = strstr(mbuf, "MemAvailable:");
            unsigned long long v = 0;
            if (mt && sscanf(mt + 9, "%llu", &v) == 1) mem_tot_kb = (uint64_t)v;
            if (ma && sscanf(ma + 13, "%llu", &v) == 1) mem_avail_kb = (uint64_t)v;
        }
        double ram_tot_gb  = (double)mem_tot_kb / (1024.0 * 1024.0);
        double ram_used_gb = (mem_tot_kb > mem_avail_kb) ? ((double)(mem_tot_kb - mem_avail_kb) / (1024.0 * 1024.0)) : 0.0;

        /* Probe AMD/Intel DRM GPU VRAM via sysfs */
        double vram_used_gb = 0.0, vram_tot_gb = 0.0;
        for (int c = 0; c < 4; c++) {
            char vt_p[128], vu_p[128], vt_s[64] = "", vu_s[64] = "";
            snprintf(vt_p, sizeof(vt_p), "/sys/class/drm/card%d/device/mem_info_vram_total", c);
            snprintf(vu_p, sizeof(vu_p), "/sys/class/drm/card%d/device/mem_info_vram_used", c);
            if (lx_read_small_file(vt_p, vt_s, sizeof(vt_s)) && lx_read_small_file(vu_p, vu_s, sizeof(vu_s))) {
                double tot_b  = strtod(vt_s, NULL);
                double used_b = strtod(vu_s, NULL);
                if (tot_b > 0.0) {
                    vram_tot_gb  = tot_b / (1024.0 * 1024.0 * 1024.0);
                    vram_used_gb = used_b / (1024.0 * 1024.0 * 1024.0);
                    break;
                }
            }
        }

        /* Probe peak hwmon temperature */
        double max_temp_c = 0.0;
        DIR *hd = opendir("/sys/class/hwmon");
        if (hd) {
            struct dirent *he;
            while ((he = readdir(hd)) != NULL) {
                if (he->d_name[0] == '.') continue;
                for (int t = 1; t <= 4; t++) {
                    char tp[320], ts_buf[32] = "";
                    snprintf(tp, sizeof(tp), "/sys/class/hwmon/%.240s/temp%d_input", he->d_name, t);
                    if (lx_read_small_file(tp, ts_buf, sizeof(ts_buf))) {
                        double mc = strtod(ts_buf, NULL) / 1000.0;
                        if (mc > 5.0 && mc < 130.0 && mc > max_temp_c) max_temp_c = mc;
                    }
                }
            }
            closedir(hd);
        }

        double up_s = 0.0;
        char ubuf[64] = "";
        if (lx_read_small_file("/proc/uptime", ubuf, sizeof(ubuf))) up_s = strtod(ubuf, NULL);
        int up_h = (int)(up_s / 3600.0);
        int up_m = ((int)up_s % 3600) / 60;

        if (vram_tot_gb > 0.1) {
            snprintf(res->summary, sizeof(res->summary),
                     "CPU %.0f%%, RAM %.1f/%.1f GB, VRAM %.1f/%.1f GB, peak temp %.0f C, uptime %dh %dm.",
                     cpu_pct, ram_used_gb, ram_tot_gb, vram_used_gb, vram_tot_gb, max_temp_c, up_h, up_m);
        } else {
            snprintf(res->summary, sizeof(res->summary),
                     "CPU %.0f%%, RAM %.1f/%.1f GB, peak temp %.0f C, uptime %dh %dm.",
                     cpu_pct, ram_used_gb, ram_tot_gb, max_temp_c, up_h, up_m);
        }
        snprintf(res->data, sizeof(res->data),
                 "cpu_pct=%.1f\nram_used_gb=%.2f\nram_total_gb=%.2f\nvram_used_gb=%.2f\nvram_total_gb=%.2f\npeak_temp_c=%.1f\nuptime_s=%.0f\n",
                 cpu_pct, ram_used_gb, ram_tot_gb, vram_used_gb, vram_tot_gb, max_temp_c, up_s);
        res->ok = true;
        return true;
    }

    if (rosie_str_ieq(verb, "sys.gpu")) {
        rosie_strlcpy(res->backend, "linux-drm-sysfs", sizeof(res->backend));
        double vram_used_gb = 0.0, vram_tot_gb = 0.0;
        int gpu_busy = -1;
        for (int c = 0; c < 4; c++) {
            char vt_p[128], vu_p[128], gb_p[128], vt_s[64] = "", vu_s[64] = "", gb_s[32] = "";
            snprintf(vt_p, sizeof(vt_p), "/sys/class/drm/card%d/device/mem_info_vram_total", c);
            snprintf(vu_p, sizeof(vu_p), "/sys/class/drm/card%d/device/mem_info_vram_used", c);
            snprintf(gb_p, sizeof(gb_p), "/sys/class/drm/card%d/device/gpu_busy_percent", c);
            if (lx_read_small_file(vt_p, vt_s, sizeof(vt_s)) && lx_read_small_file(vu_p, vu_s, sizeof(vu_s))) {
                double tot_b  = strtod(vt_s, NULL);
                double used_b = strtod(vu_s, NULL);
                if (tot_b > 0.0) {
                    vram_tot_gb  = tot_b / (1024.0 * 1024.0 * 1024.0);
                    vram_used_gb = used_b / (1024.0 * 1024.0 * 1024.0);
                    if (lx_read_small_file(gb_p, gb_s, sizeof(gb_s))) {
                        gpu_busy = atoi(gb_s);
                    }
                    break;
                }
            }
        }
        if (vram_tot_gb > 0.1) {
            double pct = (vram_used_gb * 100.0) / vram_tot_gb;
            double free_gb = (vram_tot_gb > vram_used_gb) ? (vram_tot_gb - vram_used_gb) : 0.0;
            if (gpu_busy >= 0) {
                snprintf(res->summary, sizeof(res->summary),
                         "GPU VRAM is %.1f GB used out of %.1f GB (%.0f%% used, %.1f GB free), with GPU load at %d%%.",
                         vram_used_gb, vram_tot_gb, pct, free_gb, gpu_busy);
            } else {
                snprintf(res->summary, sizeof(res->summary),
                         "GPU VRAM is %.1f GB used out of %.1f GB (%.0f%% used, %.1f GB free).",
                         vram_used_gb, vram_tot_gb, pct, free_gb);
            }
            snprintf(res->data, sizeof(res->data),
                     "vram_used_gb=%.2f\nvram_total_gb=%.2f\nvram_free_gb=%.2f\nvram_used_pct=%.1f\ngpu_busy_pct=%d\n",
                     vram_used_gb, vram_tot_gb, free_gb, pct, gpu_busy);
            res->ok = true;
            return true;
        }
        rosie_strlcpy(res->summary, "GPU VRAM telemetry is not exposed by this system's graphics driver.", sizeof(res->summary));
        res->ok = true;
        return true;
    }

    if (rosie_str_ieq(verb, "sys.disk")) {
        rosie_strlcpy(res->backend, "posix-statvfs", sizeof(res->backend));
        const char *path = arg1[0] ? arg1 : "/";
        struct statvfs sv;
        if (statvfs(path, &sv) == 0 && sv.f_blocks > 0u) {
            double tot = (double)sv.f_blocks * (double)sv.f_frsize / (1024.0 * 1024.0 * 1024.0);
            double avail = (double)sv.f_bavail * (double)sv.f_frsize / (1024.0 * 1024.0 * 1024.0);
            double used = tot - avail;
            double pct = (tot > 0.0) ? (used * 100.0 / tot) : 0.0;
            snprintf(res->summary, sizeof(res->summary),
                     "Disk %s: %.1f GB free out of %.1f GB (%.0f%% used).", path, avail, tot, pct);
            snprintf(res->data, sizeof(res->data), "path=%s\nfree_gb=%.2f\nused_gb=%.2f\ntotal_gb=%.2f\nused_pct=%.1f\n",
                     path, avail, used, tot, pct);
            res->ok = true;
            return true;
        }
        rosie_strlcpy(res->error, "statvfs failed for target path", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.top") || rosie_str_ieq(verb, "sys.proc.list")) {
        rosie_strlcpy(res->backend, "linux-procfs", sizeof(res->backend));
        LxProcEntry procs[64];
        size_t total_matched = 0u;
        size_t n = lx_scan_procs(procs, 64u, rosie_str_ieq(verb, "sys.proc.list") ? arg1 : NULL, &total_matched);
        size_t show = (n < 10u) ? n : 10u;
        RosieStr sb;
        rosie_str_init(&sb, 512u);
        for (size_t i = 0u; i < show; i++) {
            rosie_str_append_fmt(&sb, "%d\t%s\t%.1f MB\n",
                                 procs[i].pid, procs[i].comm, (double)procs[i].rss_kb / 1024.0);
        }
        rosie_strlcpy(res->data, sb.data ? sb.data : "", sizeof(res->data));
        rosie_str_clear(&sb);
        if (show > 0u) {
            RosieStr sum;
            rosie_str_init(&sum, 256u);
            size_t spoken = (show < 4u) ? show : 4u;
            rosie_str_append(&sum, "Top memory processes: ");
            for (size_t i = 0u; i < spoken; i++) {
                double mb = (double)procs[i].rss_kb / 1024.0;
                if (i > 0u) rosie_str_append(&sum, (i + 1u == spoken) ? ", and " : ", ");
                if (mb >= 1024.0) {
                    rosie_str_append_fmt(&sum, "%s at %.1f GB", procs[i].comm, mb / 1024.0);
                } else {
                    rosie_str_append_fmt(&sum, "%s at %.0f MB", procs[i].comm, mb);
                }
            }
            rosie_str_append_fmt(&sum, " (%zu process%s scanned).",
                                 total_matched, total_matched == 1u ? "" : "es");
            rosie_strlcpy(res->summary, sum.data ? sum.data : "", sizeof(res->summary));
            rosie_str_clear(&sum);
        } else {
            rosie_strlcpy(res->summary, "No matching processes found.", sizeof(res->summary));
        }
        res->ok = true;
        return true;
    }

    if (rosie_str_ieq(verb, "sys.ports")) {
        rosie_strlcpy(res->backend, "linux-proc-net-tcp", sizeof(res->backend));
        uint16_t ports[64];
        size_t pcnt = 0u;
        const char *files[2] = { "/proc/net/tcp", "/proc/net/tcp6" };
        for (int f = 0; f < 2; f++) {
            FILE *fp = fopen(files[f], "r");
            if (!fp) continue;
            char line[256];
            (void)fgets(line, sizeof(line), fp); /* skip header */
            while (fgets(line, sizeof(line), fp) && pcnt < 64u) {
                char local[80] = "", rem[80] = "";
                unsigned int st = 0u;
                if (sscanf(line, "%*u: %79s %79s %x", local, rem, &st) == 3 && st == 0x0Au) {
                    const char *colon = strrchr(local, ':');
                    if (colon) {
                        uint16_t port = (uint16_t)strtoul(colon + 1, NULL, 16);
                        bool dup = false;
                        for (size_t k = 0u; k < pcnt; k++) if (ports[k] == port) { dup = true; break; }
                        if (!dup && port > 0u) ports[pcnt++] = port;
                    }
                }
            }
            fclose(fp);
        }
        /* Sort listening ports ascending for clean human & LLM readability */
        for (size_t i = 0u; i < pcnt; i++) {
            for (size_t j = i + 1u; j < pcnt; j++) {
                if (ports[j] < ports[i]) {
                    uint16_t tmp = ports[i];
                    ports[i] = ports[j];
                    ports[j] = tmp;
                }
            }
        }
        RosieStr sb;
        rosie_str_init(&sb, 256u);
        for (size_t i = 0u; i < pcnt; i++) {
            rosie_str_append_fmt(&sb, "%s%u", i > 0u ? ", " : "", (unsigned)ports[i]);
        }
        rosie_strlcpy(res->data, sb.data ? sb.data : "", sizeof(res->data));
        snprintf(res->summary, sizeof(res->summary), "%zu listening TCP port%s: %.200s",
                 pcnt, pcnt == 1u ? "" : "s", sb.data ? sb.data : "none");
        rosie_str_clear(&sb);
        res->ok = true;
        return true;
    }

    /* --- 7. PROCESS KILL (Tier-2 + Tier-3 Protected Process & UID Guard) --- */
    if (rosie_str_ieq(verb, "sys.proc.kill") || rosie_str_ieq(verb, "sys.proc.force_kill")) {
        rosie_strlcpy(res->backend, "posix-kill", sizeof(res->backend));
        if (!arg1[0]) { rosie_strlcpy(res->error, "missing pid or process name", sizeof(res->error)); return false; }
        int sig = rosie_str_ieq(verb, "sys.proc.force_kill") ? SIGKILL : SIGTERM;
        int pid = 0;
        char comm[64] = "";
        bool all_digits = true;
        for (const char *p = arg1; *p; p++) if (!isdigit((unsigned char)*p)) { all_digits = false; break; }
        if (all_digits) {
            pid = atoi(arg1);
            char cp[64];
            snprintf(cp, sizeof(cp), "/proc/%d/comm", pid);
            (void)lx_read_small_file(cp, comm, sizeof(comm));
        } else {
            LxProcEntry procs[32];
            size_t n = lx_scan_procs(procs, 32u, arg1, NULL);
            if (n > 0u) { pid = procs[0].pid; rosie_strlcpy(comm, procs[0].comm, sizeof(comm)); }
        }
        if (pid <= 1 || pid == (int)getpid() || rosie_os_ctrl_is_protected_process(comm)) {
            res->authz = ROSIE_AUTHZ_DENY;
            rosie_strlcpy(res->error, "refused to signal protected or system process", sizeof(res->error));
            return false;
        }
        uid_t puid = (uid_t)-1;
        if (!lx_proc_uid(pid, &puid) || puid != getuid()) {
            res->authz = ROSIE_AUTHZ_DENY;
            rosie_strlcpy(res->error, "cannot signal process owned by another user", sizeof(res->error));
            return false;
        }
        if (kill((pid_t)pid, sig) == 0) {
            snprintf(res->summary, sizeof(res->summary), "Sent %s to %s (PID %d).",
                     sig == SIGKILL ? "SIGKILL" : "SIGTERM", comm[0] ? comm : arg1, pid);
            res->ok = true;
            return true;
        }
        rosie_strlcpy(res->error, strerror(errno), sizeof(res->error));
        return false;
    }

    /* --- 8. BACKGROUND SERVICES --- */
    if (strncmp(verb, "sys.svc.", 8) == 0) {
        if (!ctrl_probe_exe("systemctl")) {
            rosie_strlcpy(res->error, "systemctl not available", sizeof(res->error));
            return false;
        }
        rosie_strlcpy(res->backend, "systemd-user", sizeof(res->backend));
        if (rosie_str_ieq(verb, "sys.svc.list")) {
            const char *argv[] = { "systemctl", "--user", "list-units", "--type=service", "--state=running", "--no-pager", "--plain", "--no-legend", NULL };
            if (ctrl_run_argv(argv, 3000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->data, out, sizeof(res->data));
                rosie_strlcpy(res->summary, "Listed running user services.", sizeof(res->summary));
                res->ok = true;
                return true;
            }
        } else if (rosie_str_ieq(verb, "sys.svc.status") && arg1[0]) {
            const char *argv[] = { "systemctl", "--user", "is-active", arg1, NULL };
            if (ctrl_run_argv(argv, 2500, &ec, out, sizeof(out))) {
                rosie_str_trim_inplace(out);
                if (!out[0] || rosie_str_ieq(out, "inactive")) {
                    char sys_out[128] = "";
                    int sec = -1;
                    const char *sargv[] = { "systemctl", "is-active", arg1, NULL };
                    if (ctrl_run_argv(sargv, 2500, &sec, sys_out, sizeof(sys_out)) && sys_out[0]) {
                        rosie_str_trim_inplace(sys_out);
                        if (rosie_str_ieq(sys_out, "active")) rosie_strlcpy(out, sys_out, sizeof(out));
                    }
                }
                snprintf(res->summary, sizeof(res->summary), "Service %.120s is %.64s.", arg1, out[0] ? out : "unknown");
                rosie_strlcpy(res->data, out, sizeof(res->data));
                res->ok = true;
                return true;
            }
        } else if (rosie_str_ieq(verb, "sys.svc.logs") && arg1[0]) {
            const char *argv[] = { "journalctl", "--user", "-u", arg1, "-n", "12", "--no-pager", "-o", "short-iso", NULL };
            if (ctrl_run_argv(argv, 3000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Fetched recent logs for %s.", arg1);
                res->ok = true;
                return true;
            }
        } else if ((rosie_str_ieq(verb, "sys.svc.start") || rosie_str_ieq(verb, "sys.svc.stop") ||
                    rosie_str_ieq(verb, "sys.svc.restart")) && arg1[0]) {
            const char *act = rosie_str_ieq(verb, "sys.svc.start") ? "start"
                            : rosie_str_ieq(verb, "sys.svc.stop") ? "stop" : "restart";
            const char *argv[] = { "systemctl", "--user", act, arg1, NULL };
            if (ctrl_run_argv(argv, 5000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Service %s %sed.", arg1, act);
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, out[0] ? out : "service command failed", sizeof(res->error));
        return false;
    }

    /* --- 9. CLIPBOARD & BOUNDED FILE SEARCH --- */
    if (rosie_str_ieq(verb, "sys.clip.read")) {
        if (ctrl_probe_exe("wl-paste")) {
            rosie_strlcpy(res->backend, "wl-clipboard", sizeof(res->backend));
            const char *argv[] = { "wl-paste", "--no-newline", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Clipboard (%zu chars).", strlen(out));
                res->ok = true;
                return true;
            }
        } else if (ctrl_probe_exe("xclip")) {
            rosie_strlcpy(res->backend, "xclip", sizeof(res->backend));
            const char *argv[] = { "xclip", "-selection", "clipboard", "-o", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_strlcpy(res->data, out, sizeof(res->data));
                snprintf(res->summary, sizeof(res->summary), "Clipboard (%zu chars).", strlen(out));
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "clipboard empty or unavailable", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.clip.write") || rosie_str_ieq(verb, "sys.clip.clear")) {
        const char *payload = rosie_str_ieq(verb, "sys.clip.clear") ? "" : arg1;
        if (ctrl_probe_exe("wl-copy")) {
            rosie_strlcpy(res->backend, "wl-clipboard", sizeof(res->backend));
            if (rosie_str_ieq(verb, "sys.clip.clear")) {
                const char *argv[] = { "wl-copy", "--clear", NULL };
                if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                    rosie_strlcpy(res->summary, "Cleared clipboard.", sizeof(res->summary));
                    res->ok = true;
                    return true;
                }
            } else {
                const char *argv[] = { "wl-copy", NULL };
                if (ctrl_pipe_stdin_argv(argv, payload, 2000)) {
                    rosie_strlcpy(res->summary, "Copied text to clipboard.", sizeof(res->summary));
                    res->ok = true;
                    return true;
                }
            }
        } else if (ctrl_probe_exe("xclip")) {
            rosie_strlcpy(res->backend, "xclip", sizeof(res->backend));
            const char *argv[] = { "xclip", "-selection", "clipboard", NULL };
            if (ctrl_pipe_stdin_argv(argv, payload, 2000)) {
                rosie_strlcpy(res->summary, rosie_str_ieq(verb, "sys.clip.clear") ? "Cleared clipboard." : "Copied text to clipboard.", sizeof(res->summary));
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "clipboard write unavailable", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.fs.find")) {
        rosie_strlcpy(res->backend, "portable-c17-walk", sizeof(res->backend));
        char dir[512] = "";
        if (arg2[0]) rosie_strlcpy(dir, arg2, sizeof(dir));
        else (void)rosie_os_known_dir(ROSIE_KDIR_HOME, dir, sizeof(dir));
        size_t n = rosie_os_ctrl_find_files(dir, arg1, res->data, sizeof(res->data));
        snprintf(res->summary, sizeof(res->summary), "Found %zu file%s matching '%s'.", n, n == 1u ? "" : "s", arg1);
        res->ok = true;
        return true;
    }

    /* --- 10. NOTIFICATIONS, DND & TIMERS --- */
    if (rosie_str_ieq(verb, "sys.notify")) {
        const char *title = arg1[0] ? arg1 : "Rosie";
        const char *body  = arg2[0] ? arg2 : "";
        if (ctrl_probe_exe("notify-send")) {
            rosie_strlcpy(res->backend, "notify-send", sizeof(res->backend));
            const char *argv[] = { "notify-send", title, body, NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Sent notification: %.120s.", title);
                res->ok = true;
                return true;
            }
        } else if (ctrl_probe_exe("gdbus")) {
            rosie_strlcpy(res->backend, "freedesktop-dbus", sizeof(res->backend));
            const char *argv[] = {
                "gdbus", "call", "--session",
                "--dest", "org.freedesktop.Notifications",
                "--object-path", "/org/freedesktop/Notifications",
                "--method", "org.freedesktop.Notifications.Notify",
                "Rosie", "0", "", title, body, "[]", "{}", "5000", NULL
            };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Sent notification: %.120s.", title);
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "desktop notification backend unavailable", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.dnd")) {
        const char *mode = arg1[0] ? arg1 : "status";
        if (ctrl_probe_exe("swaync-client")) {
            rosie_strlcpy(res->backend, "swaync", sizeof(res->backend));
            const char *flag = rosie_str_ieq(mode, "on") ? "-dn"
                             : rosie_str_ieq(mode, "off") ? "-df"
                             : rosie_str_ieq(mode, "toggle") ? "-d" : "-D";
            const char *argv[] = { "swaync-client", flag, NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_str_trim_inplace(out);
                snprintf(res->summary, sizeof(res->summary), "Do Not Disturb: %.64s.", out[0] ? out : mode);
                rosie_strlcpy(res->data, out, sizeof(res->data));
                res->ok = true;
                return true;
            }
        } else if (ctrl_probe_exe("dunstctl")) {
            rosie_strlcpy(res->backend, "dunst", sizeof(res->backend));
            const char *sub = rosie_str_ieq(mode, "on") ? "set-paused" : rosie_str_ieq(mode, "off") ? "set-paused" : "is-paused";
            const char *val = rosie_str_ieq(mode, "on") ? "true" : rosie_str_ieq(mode, "off") ? "false" : NULL;
            const char *argv[] = { "dunstctl", sub, val, NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                rosie_str_trim_inplace(out);
                snprintf(res->summary, sizeof(res->summary), "Do Not Disturb: %.64s.", out[0] ? out : mode);
                res->ok = true;
                return true;
            }
        } else if (ctrl_probe_exe("makoctl")) {
            rosie_strlcpy(res->backend, "mako", sizeof(res->backend));
            const char *argv[] = { "makoctl", "mode", rosie_str_ieq(mode, "on") ? "-a" : "-r", "do-not-disturb", NULL };
            if (ctrl_run_argv(argv, 2000, &ec, out, sizeof(out)) && ec == 0) {
                snprintf(res->summary, sizeof(res->summary), "Do Not Disturb updated (%s).", mode);
                res->ok = true;
                return true;
            }
        }
        res->needs_vision_fallback = true;
        rosie_strlcpy(res->error, "no DND notification daemon detected", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.timer")) {
        int secs = atoi(arg1);
        if (secs < 1 || secs > 86400) {
            rosie_strlcpy(res->error, "timer duration must be 1..86400 seconds", sizeof(res->error));
            return false;
        }
        rosie_strlcpy(res->backend, "posix-timer", sizeof(res->backend));
        LxTimerArgs *ta = (LxTimerArgs *)calloc(1u, sizeof(LxTimerArgs));
        if (!ta) return false;
        ta->seconds = (uint32_t)secs;
        rosie_strlcpy(ta->label, arg2[0] ? arg2 : "Timer finished!", sizeof(ta->label));
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        bool spawned = (pthread_create(&th, &attr, lx_timer_bg_thread, ta) == 0);
        pthread_attr_destroy(&attr);
        if (!spawned) { free(ta); rosie_strlcpy(res->error, "timer thread spawn failed", sizeof(res->error)); return false; }
        snprintf(res->summary, sizeof(res->summary), "Timer set for %d second%s (%s).",
                 secs, secs == 1 ? "" : "s", arg2[0] ? arg2 : "Rosie Timer");
        res->ok = true;
        return true;
    }

    rosie_strlcpy(res->error, "unsupported linux sys verb", sizeof(res->error));
    return false;
}

static const RosieOsControlHal g_native_hal = {
    .name      = "linux-universal",
    .probe_env = lx_probe_env,
    .exec_verb = lx_exec_verb,
};

/* =========================================================================
 * 4B. UNIVERSAL WINDOWS 10/11 NATIVE DRIVER (Win32 APIs, ZERO sh -c!)
 * ========================================================================= */
#elif defined(_WIN32)

typedef struct {
    const char *needle_low;
    HWND        found;
    RosieStr   *list_sb;
    size_t      count;
} WinEnumCtx;

static BOOL CALLBACK win_enum_windows_cb(HWND hwnd, LPARAM lp) {
    WinEnumCtx *wc = (WinEnumCtx *)lp;
    if (!IsWindowVisible(hwnd)) return TRUE;
    wchar_t wt[160] = L"";
    int n = GetWindowTextW(hwnd, wt, 160);
    if (n <= 0) return TRUE;
    char title[256] = "";
    if (WideCharToMultiByte(CP_UTF8, 0, wt, -1, title, sizeof(title), NULL, NULL) <= 0) return TRUE;
    if (wc->list_sb && wc->count < 24u) {
        rosie_str_append_fmt(wc->list_sb, "%s\n", title);
        wc->count++;
    }
    if (wc->needle_low && !wc->found && os_str_contains_low(title, wc->needle_low)) {
        wc->found = hwnd;
    }
    return TRUE;
}

static uint32_t win_probe_env(void *ctx, RosieOsEnvInfo *out) {
    (void)ctx;
    memset(out, 0, sizeof(*out));
    rosie_strlcpy(out->os_name,       "win32",     sizeof(out->os_name));
    rosie_strlcpy(out->desktop_env,   "win32-dwm", sizeof(out->desktop_env));
    rosie_strlcpy(out->audio_backend, "win32-mm",  sizeof(out->audio_backend));
    rosie_strlcpy(out->net_backend,   "netsh",     sizeof(out->net_backend));
    rosie_strlcpy(out->svc_backend,   "win32-scm", sizeof(out->svc_backend));
    out->caps = ROSIE_OSCAP_AUDIO | ROSIE_OSCAP_NETWORK | ROSIE_OSCAP_POWER |
                ROSIE_OSCAP_WINDOWS | ROSIE_OSCAP_TELEMETRY | ROSIE_OSCAP_PROCESS |
                ROSIE_OSCAP_SERVICES | ROSIE_OSCAP_CLIPBOARD | ROSIE_OSCAP_FILES_SEARCH;
    return out->caps;
}

static bool win_exec_verb(void *ctx,
                          const RosieOsEnvInfo *env,
                          const char *verb,
                          const char *arg1,
                          const char *arg2,
                          RosieOsCtrlResult *res) {
    (void)ctx; (void)env;
    int ec = -1;
    char out[2048] = "";

    if (rosie_str_ieq(verb, "sys.health") || rosie_str_ieq(verb, "sys.gpu")) {
        rosie_strlcpy(res->backend, "win32-kernel", sizeof(res->backend));
        MEMORYSTATUSEX ms;
        memset(&ms, 0, sizeof(ms));
        ms.dwLength = (DWORD)sizeof(ms);
        GlobalMemoryStatusEx(&ms);
        double tot_gb  = (double)ms.ullTotalPhys / (1024.0 * 1024.0 * 1024.0);
        double used_gb = (double)(ms.ullTotalPhys - ms.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0);
        ULONGLONG up_s = GetTickCount64() / 1000ULL;
        snprintf(res->summary, sizeof(res->summary),
                 "RAM %.1f/%.1f GB (%lu%% used), uptime %lluh %llum.",
                 used_gb, tot_gb, (unsigned long)ms.dwMemoryLoad,
                 (unsigned long long)(up_s / 3600ULL), (unsigned long long)((up_s % 3600ULL) / 60ULL));
        snprintf(res->data, sizeof(res->data), "ram_used_gb=%.2f\nram_total_gb=%.2f\nmem_load=%lu\nuptime_s=%llu\n",
                 used_gb, tot_gb, (unsigned long)ms.dwMemoryLoad, (unsigned long long)up_s);
        res->ok = true;
        return true;
    }

    if (rosie_str_ieq(verb, "sys.disk")) {
        rosie_strlcpy(res->backend, "win32-disk", sizeof(res->backend));
        const char *p = arg1[0] ? arg1 : "C:\\";
        wchar_t wp[260];
        if (MultiByteToWideChar(CP_UTF8, 0, p, -1, wp, 260) > 0) {
            ULARGE_INTEGER avail, tot, fr;
            if (GetDiskFreeSpaceExW(wp, &avail, &tot, &fr) && tot.QuadPart > 0ULL) {
                double t_gb = (double)tot.QuadPart / (1024.0 * 1024.0 * 1024.0);
                double a_gb = (double)avail.QuadPart / (1024.0 * 1024.0 * 1024.0);
                snprintf(res->summary, sizeof(res->summary), "Disk %s: %.1f GB free out of %.1f GB.", p, a_gb, t_gb);
                res->ok = true;
                return true;
            }
        }
        rosie_strlcpy(res->error, "GetDiskFreeSpaceExW failed", sizeof(res->error));
        return false;
    }

    if (rosie_str_ieq(verb, "sys.power.battery")) {
        rosie_strlcpy(res->backend, "win32-power", sizeof(res->backend));
        SYSTEM_POWER_STATUS sps;
        if (GetSystemPowerStatus(&sps)) {
            if (sps.BatteryFlag == 128u || sps.BatteryLifePercent == 255u) {
                rosie_strlcpy(res->summary, "Running on AC desktop power (no battery).", sizeof(res->summary));
            } else {
                snprintf(res->summary, sizeof(res->summary), "Battery is at %u%% (%s).",
                         (unsigned)sps.BatteryLifePercent, sps.ACLineStatus == 1u ? "charging" : "discharging");
            }
            res->ok = true;
            return true;
        }
        return false;
    }

    if (rosie_str_ieq(verb, "sys.power.lock")) {
        rosie_strlcpy(res->backend, "win32-user32", sizeof(res->backend));
        if (LockWorkStation()) {
            rosie_strlcpy(res->summary, "Locked Windows workstation.", sizeof(res->summary));
            res->ok = true;
            return true;
        }
        return false;
    }

    if (rosie_str_ieq(verb, "sys.power.reboot") || rosie_str_ieq(verb, "sys.power.shutdown")) {
        rosie_strlcpy(res->backend, "win32-shutdown", sizeof(res->backend));
        const char *flag = rosie_str_ieq(verb, "sys.power.reboot") ? "/r" : "/s";
        const char *argv[] = { "shutdown.exe", flag, "/t", "5", NULL };
        if (ctrl_run_argv(argv, 3000, &ec, out, sizeof(out)) && ec == 0) {
            snprintf(res->summary, sizeof(res->summary), "Scheduled Windows %s in 5 seconds.",
                     rosie_str_ieq(verb, "sys.power.reboot") ? "reboot" : "shutdown");
            res->ok = true;
            return true;
        }
        return false;
    }

    if (rosie_str_ieq(verb, "sys.win.list") || rosie_str_ieq(verb, "sys.win.focus") || rosie_str_ieq(verb, "sys.win.close")) {
        rosie_strlcpy(res->backend, "win32-user32", sizeof(res->backend));
        RosieStr sb;
        rosie_str_init(&sb, 1024u);
        char *nlow = arg1[0] ? rosie_utf8_tolower(arg1) : NULL;
        WinEnumCtx wc = { .needle_low = nlow, .found = NULL, .list_sb = rosie_str_ieq(verb, "sys.win.list") ? &sb : NULL, .count = 0u };
        EnumWindows(win_enum_windows_cb, (LPARAM)&wc);
        free(nlow);
        if (rosie_str_ieq(verb, "sys.win.list")) {
            rosie_strlcpy(res->data, sb.data ? sb.data : "", sizeof(res->data));
            snprintf(res->summary, sizeof(res->summary), "Found %zu open window%s.", wc.count, wc.count == 1u ? "" : "s");
            rosie_str_clear(&sb);
            res->ok = true;
            return true;
        }
        rosie_str_clear(&sb);
        if (!wc.found) { rosie_strlcpy(res->error, "matching window not found", sizeof(res->error)); return false; }
        if (rosie_str_ieq(verb, "sys.win.focus")) {
            ShowWindow(wc.found, SW_RESTORE);
            SetForegroundWindow(wc.found);
            snprintf(res->summary, sizeof(res->summary), "Focused %s.", arg1);
            res->ok = true;
            return true;
        }
        PostMessageW(wc.found, WM_CLOSE, 0, 0);
        snprintf(res->summary, sizeof(res->summary), "Requested close for %s.", arg1);
        res->ok = true;
        return true;
    }

    if (rosie_str_ieq(verb, "sys.proc.list") || rosie_str_ieq(verb, "sys.top") ||
        rosie_str_ieq(verb, "sys.proc.kill") || rosie_str_ieq(verb, "sys.proc.force_kill")) {
        rosie_strlcpy(res->backend, "win32-toolhelp32", sizeof(res->backend));
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0u);
        if (snap == INVALID_HANDLE_VALUE) return false;
        PROCESSENTRY32W pe;
        pe.dwSize = (DWORD)sizeof(pe);
        RosieStr sb;
        rosie_str_init(&sb, 1024u);
        char *flow = arg1[0] ? rosie_utf8_tolower(arg1) : NULL;
        DWORD match_pid = 0u;
        char match_nm[128] = "";
        size_t cnt = 0u;
        if (Process32FirstW(snap, &pe)) {
            do {
                char nm[128] = "";
                WideCharToMultiByte(CP_UTF8, 0, pe.szExeFile, -1, nm, sizeof(nm), NULL, NULL);
                if (flow && !os_str_contains_low(nm, flow)) continue;
                if (cnt < 20u) rosie_str_append_fmt(&sb, "%lu\t%s\n", (unsigned long)pe.th32ProcessID, nm);
                if (match_pid == 0u) { match_pid = pe.th32ProcessID; rosie_strlcpy(match_nm, nm, sizeof(match_nm)); }
                cnt++;
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        free(flow);
        if (rosie_str_ieq(verb, "sys.proc.list") || rosie_str_ieq(verb, "sys.top")) {
            rosie_strlcpy(res->data, sb.data ? sb.data : "", sizeof(res->data));
            snprintf(res->summary, sizeof(res->summary), "%zu process%s found.", cnt, cnt == 1u ? "" : "es");
            rosie_str_clear(&sb);
            res->ok = true;
            return true;
        }
        rosie_str_clear(&sb);
        DWORD pid = (isdigit((unsigned char)arg1[0])) ? (DWORD)strtoul(arg1, NULL, 10) : match_pid;
        if (pid <= 4u || pid == GetCurrentProcessId() || rosie_os_ctrl_is_protected_process(match_nm[0] ? match_nm : arg1)) {
            res->authz = ROSIE_AUTHZ_DENY;
            rosie_strlcpy(res->error, "refused to terminate protected process", sizeof(res->error));
            return false;
        }
        HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
        if (!hp) { rosie_strlcpy(res->error, "OpenProcess denied", sizeof(res->error)); return false; }
        BOOL ok = TerminateProcess(hp, 1u);
        CloseHandle(hp);
        if (ok) {
            snprintf(res->summary, sizeof(res->summary), "Terminated PID %lu.", (unsigned long)pid);
            res->ok = true;
            return true;
        }
        return false;
    }

    if (rosie_str_ieq(verb, "sys.clip.read")) {
        rosie_strlcpy(res->backend, "win32-clipboard", sizeof(res->backend));
        if (!OpenClipboard(NULL)) return false;
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        bool ok = false;
        if (h) {
            const wchar_t *ws = (const wchar_t *)GlobalLock(h);
            if (ws) {
                WideCharToMultiByte(CP_UTF8, 0, ws, -1, res->data, (int)sizeof(res->data), NULL, NULL);
                GlobalUnlock(h);
                snprintf(res->summary, sizeof(res->summary), "Clipboard (%zu chars).", strlen(res->data));
                ok = true;
            }
        }
        CloseClipboard();
        res->ok = ok;
        return ok;
    }

    if (rosie_str_ieq(verb, "sys.clip.write") || rosie_str_ieq(verb, "sys.clip.clear")) {
        rosie_strlcpy(res->backend, "win32-clipboard", sizeof(res->backend));
        if (!OpenClipboard(NULL)) return false;
        EmptyClipboard();
        if (rosie_str_ieq(verb, "sys.clip.write") && arg1[0]) {
            int wlen = MultiByteToWideChar(CP_UTF8, 0, arg1, -1, NULL, 0);
            if (wlen > 0) {
                HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (size_t)wlen * sizeof(wchar_t));
                if (hg) {
                    wchar_t *dst = (wchar_t *)GlobalLock(hg);
                    if (dst) {
                        MultiByteToWideChar(CP_UTF8, 0, arg1, -1, dst, wlen);
                        GlobalUnlock(hg);
                        SetClipboardData(CF_UNICODETEXT, hg);
                    } else {
                        GlobalFree(hg);
                    }
                }
            }
        }
        CloseClipboard();
        rosie_strlcpy(res->summary, rosie_str_ieq(verb, "sys.clip.clear") ? "Cleared clipboard." : "Copied text to clipboard.", sizeof(res->summary));
        res->ok = true;
        return true;
    }

    if (rosie_str_ieq(verb, "sys.fs.find")) {
        rosie_strlcpy(res->backend, "portable-c17-walk", sizeof(res->backend));
        char dir[512] = "";
        if (arg2[0]) rosie_strlcpy(dir, arg2, sizeof(dir));
        else (void)rosie_os_known_dir(ROSIE_KDIR_HOME, dir, sizeof(dir));
        size_t n = rosie_os_ctrl_find_files(dir, arg1, res->data, sizeof(res->data));
        snprintf(res->summary, sizeof(res->summary), "Found %zu file%s matching '%s'.", n, n == 1u ? "" : "s", arg1);
        res->ok = true;
        return true;
    }

    if (rosie_str_ieq(verb, "sys.net.status") || rosie_str_ieq(verb, "sys.net.ip")) {
        rosie_strlcpy(res->backend, "win32-ipconfig", sizeof(res->backend));
        const char *argv[] = { "ipconfig.exe", NULL };
        if (ctrl_run_argv(argv, 3000, &ec, out, sizeof(out)) && ec == 0) {
            rosie_strlcpy(res->data, out, sizeof(res->data));
            rosie_strlcpy(res->summary, "Network interfaces retrieved.", sizeof(res->summary));
            res->ok = true;
            return true;
        }
        return false;
    }

    if (rosie_str_ieq(verb, "sys.svc.status") && arg1[0]) {
        rosie_strlcpy(res->backend, "win32-scm", sizeof(res->backend));
        const char *argv[] = { "sc.exe", "query", arg1, NULL };
        if (ctrl_run_argv(argv, 3000, &ec, out, sizeof(out)) && ec == 0) {
            rosie_strlcpy(res->data, out, sizeof(res->data));
            snprintf(res->summary, sizeof(res->summary), "Queried Windows service %s.", arg1);
            res->ok = true;
            return true;
        }
        return false;
    }

    res->needs_vision_fallback = true;
    rosie_strlcpy(res->error, "verb requires native Win32/COM extension or vision fallback", sizeof(res->error));
    return false;
}

static const RosieOsControlHal g_native_hal = {
    .name      = "win32-native",
    .probe_env = win_probe_env,
    .exec_verb = win_exec_verb,
};

/* =========================================================================
 * 4C. macOS DRIVER STUB (Clean Compilation Ready)
 * ========================================================================= */
#else

static uint32_t mac_probe_env(void *ctx, RosieOsEnvInfo *out) {
    (void)ctx;
    memset(out, 0, sizeof(*out));
    rosie_strlcpy(out->os_name,       "macos",     sizeof(out->os_name));
    rosie_strlcpy(out->desktop_env,   "aqua",      sizeof(out->desktop_env));
    rosie_strlcpy(out->audio_backend, "osascript", sizeof(out->audio_backend));
    rosie_strlcpy(out->net_backend,   "networksetup", sizeof(out->net_backend));
    rosie_strlcpy(out->svc_backend,   "launchctl", sizeof(out->svc_backend));
    out->caps = ROSIE_OSCAP_FILES_SEARCH | ROSIE_OSCAP_AUDIO | ROSIE_OSCAP_CLIPBOARD;
    return out->caps;
}

static bool mac_exec_verb(void *ctx, const RosieOsEnvInfo *env,
                          const char *verb, const char *arg1, const char *arg2,
                          RosieOsCtrlResult *res) {
    (void)ctx; (void)env;
    if (rosie_str_ieq(verb, "sys.fs.find")) {
        char dir[512] = "";
        if (arg2[0]) rosie_strlcpy(dir, arg2, sizeof(dir));
        else (void)rosie_os_known_dir(ROSIE_KDIR_HOME, dir, sizeof(dir));
        size_t n = rosie_os_ctrl_find_files(dir, arg1, res->data, sizeof(res->data));
        snprintf(res->summary, sizeof(res->summary), "Found %zu file%s.", n, n == 1u ? "" : "s");
        res->ok = true;
        return true;
    }
    res->needs_vision_fallback = true;
    rosie_strlcpy(res->error, "macOS native backend deferred", sizeof(res->error));
    return false;
}

static const RosieOsControlHal g_native_hal = {
    .name      = "macos-stub",
    .probe_env = mac_probe_env,
    .exec_verb = mac_exec_verb,
};
#endif

/* ---------- 5. Public Control Plane Dispatcher (RBAC + Safety + Audit) ---------- */

const RosieOsControlHal *rosie_os_ctrl_native_hal(void) {
    return &g_native_hal;
}

void rosie_os_ctrl_init(RosieOsControl *ctrl,
                        const RosieOsControlHal *hal_opt,
                        void *hal_ctx) {
    if (!ctrl) return;
    memset(ctrl, 0, sizeof(*ctrl));
    ctrl->hal     = hal_opt ? hal_opt : rosie_os_ctrl_native_hal();
    ctrl->hal_ctx = hal_ctx;
}

uint32_t rosie_os_ctrl_probe(RosieOsControl *ctrl, RosieOsEnvInfo *out_opt) {
    if (!ctrl || !ctrl->hal || !ctrl->hal->probe_env) return 0u;
    if (!ctrl->probed) {
        ctrl->hal->probe_env(ctrl->hal_ctx, &ctrl->env);
        ctrl->probed = true;
    }
    if (out_opt) *out_opt = ctrl->env;
    return ctrl->env.caps;
}

size_t rosie_os_ctrl_format_caps(RosieOsControl *ctrl, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!ctrl) return 0u;
    (void)rosie_os_ctrl_probe(ctrl, NULL);
    snprintf(out, out_cap, "os_control: os=%s, de=%s, audio=%s, net=%s, svc=%s\n",
             ctrl->env.os_name[0] ? ctrl->env.os_name : "unknown",
             ctrl->env.desktop_env[0] ? ctrl->env.desktop_env : "unknown",
             ctrl->env.audio_backend[0] ? ctrl->env.audio_backend : "none",
             ctrl->env.net_backend[0] ? ctrl->env.net_backend : "none",
             ctrl->env.svc_backend[0] ? ctrl->env.svc_backend : "none");
    return strlen(out);
}

bool rosie_os_ctrl_exec(RosieOsControl *ctrl,
                        const RosieAuthzCtx *authz,
                        const char *verb,
                        const char *arg1_opt,
                        const char *arg2_opt,
                        RosieOsCtrlResult *res) {
    RosieOsCtrlResult local;
    if (!res) res = &local;
    memset(res, 0, sizeof(*res));
    res->authz = ROSIE_AUTHZ_DENY;

    if (!ctrl || !ctrl->hal || !ctrl->hal->exec_verb || !authz || !verb || !*verb) {
        rosie_strlcpy(res->error, "invalid os_control request", sizeof(res->error));
        return false;
    }

    const RosieOsVerbSpec *sp = find_verb_spec(verb);
    if (!sp) {
        rosie_strlcpy(res->error, "unknown sys.* verb", sizeof(res->error));
        return false;
    }

    const char *a1 = arg1_opt ? arg1_opt : "";
    const char *a2 = arg2_opt ? arg2_opt : "";
    if (!rosie_os_ctrl_arg_is_safe(a1, sp->allow_spaces_a1, sp->allow_path_a1) ||
        !rosie_os_ctrl_arg_is_safe(a2, true, true)) {
        rosie_strlcpy(res->error, "unsafe characters in argument (blocked)", sizeof(res->error));
        if (ctrl->audit_path[0]) {
            (void)rosie_audit_append(ctrl->audit_path, authz, verb, a1[0] ? a1 : "(none)",
                                     ROSIE_AUTHZ_DENY, "unsafe_arg");
        }
        return false;
    }

    /* Enforce Tier-3 protected process & PID<=1 denial centrally across ALL HALs BEFORE dispatch! */
    if (rosie_str_ieq(verb, "sys.proc.kill") || rosie_str_ieq(verb, "sys.proc.force_kill")) {
        bool blocked = (!a1[0] || rosie_os_ctrl_is_protected_process(a1));
        if (!blocked) {
            bool is_num = true;
            const char *p = (a1[0] == '-' || a1[0] == '+') ? (a1 + 1) : a1;
            if (!*p) is_num = false;
            for (; *p; p++) if (!isdigit((unsigned char)*p)) { is_num = false; break; }
            if (is_num) {
                long pid_val = strtol(a1, NULL, 10);
                if (pid_val <= 1L) blocked = true;
            }
        }
        if (blocked) {
            res->authz = ROSIE_AUTHZ_DENY;
            rosie_strlcpy(res->error, "refused to signal protected or system process (Tier-3)", sizeof(res->error));
            if (ctrl->audit_path[0]) {
                (void)rosie_audit_append(ctrl->audit_path, authz, verb, a1[0] ? a1 : "(none)",
                                         ROSIE_AUTHZ_DENY, "tier3_protected_process");
            }
            return false;
        }
    }

    /* Enforce 3-Tier RBAC + Tier-2 destructive gate BEFORE touching the OS! */
    bool need_t2 = rosie_os_ctrl_requires_tier2(verb, a1);
    char reason[128] = "";
    res->authz = rosie_authz_check_cap(authz, sp->need_cap, need_t2, reason, sizeof(reason));
    if (res->authz != ROSIE_AUTHZ_ALLOW) {
        rosie_strlcpy(res->error, reason[0] ? reason : (need_t2 ? "tier-2 confirmation required" : "permission denied"),
                      sizeof(res->error));
        if (ctrl->audit_path[0]) {
            (void)rosie_audit_append(ctrl->audit_path, authz, verb, a1[0] ? a1 : "(none)",
                                     res->authz, res->error);
        }
        return false;
    }

    (void)rosie_os_ctrl_probe(ctrl, NULL);
    bool ok = ctrl->hal->exec_verb(ctrl->hal_ctx, &ctrl->env, sp->verb, a1, a2, res);
    if (ctrl->audit_path[0]) {
        (void)rosie_audit_append(ctrl->audit_path, authz, verb, a1[0] ? a1 : "(none)",
                                 res->authz, ok ? (res->backend[0] ? res->backend : "ok") : (res->error[0] ? res->error : "failed"));
    }
    return ok;
}
