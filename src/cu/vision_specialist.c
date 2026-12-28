/* Pure-C17 On-Demand Vision Grounding Specialist (`UI-Venus-1.5-8B` / `Qwen3-VL-8B`)
 * implementing Rosie Tool-Cortex v5.3 (`VISION2` Context-Preserving Zoom + 3-Scale Parallax).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "cu/vision_specialist.h"

#include "core/rosie_base.h"
#include "core/rosie_cu_ground.h"
#include "core/rosie_hw.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

struct RosieVisionSpecialist {
    char            cli_path[512];
    char            model_path[512];
    char            mmproj_path[512];
    char            model_name[128];
    char            role_tag[32];
    char            tmp_dir[256];
    bool            available;
    bool            require_mmproj;
    bool            yx_box_order; /* true for Gemma/Gemini [y1,x1,y2,x2]; false for Qwen/Venus/Owl [x1,y1,x2,y2] */
    int             n_ctx;
    uint64_t        est_vram_mb;

    /* Config-driven optional grounding capabilities (populated from [agent] in config.toml) */
    int             vision_gpu_layers;
    int             vram_reserve_mb;
    bool            ram_offload;
    int             vision_max_side;
    int             vision_max_tokens;
    bool            enable_entropy_gate;
    bool            enable_cascade;
    bool            enable_ocr_propose;
    bool            enable_ocr_anchor;
    bool            enable_4k_quadrants;
    bool            enable_micro_zoom;
    bool            enable_geom_router;
    bool            enable_foveal_kv;
    bool            enable_beam_search;
    bool            enable_backtrack;
    bool            enable_prior_expand;

    RosieVisionPriorExpandFn    prior_cb;
    void                       *prior_ud;
    RosieVisionPriorImgExpandFn prior_img_cb;
    void                       *prior_img_ud;
    RosieVisionGeomRouterFn     geom_router_cb;
    void                       *geom_router_ud;
    RosieVisionTextProposeFn    text_prop_cb;
    void                       *text_prop_ud;
    RosieVisionTextAnchorsFn    text_anchors_cb;
    void                       *text_anchors_ud;
    RosieCuVisionMeta        last_meta;
    bool                     has_last_meta;

    pid_t           pid;
    FILE           *to_child;
    int             from_fd;
    char            rx_buf[16384];
    size_t          rx_len;
    pthread_mutex_t mu;
};

static void update_model_meta(RosieVisionSpecialist *vs) {
    vs->model_name[0] = '\0';
    vs->yx_box_order  = false;
    vs->est_vram_mb   = 0u;
    if (!vs->model_path[0]) return;
    const char *slash = strrchr(vs->model_path, '/');
    const char *base  = slash ? (slash + 1) : vs->model_path;
    rosie_strlcpy(vs->model_name, base, sizeof(vs->model_name));
    char *low = rosie_utf8_tolower(base);
    if (low) {
        vs->yx_box_order = (strstr(low, "gemma") != NULL || strstr(low, "gemini") != NULL);
        free(low);
    }
    struct stat st;
    uint64_t bytes = 0u;
    if (stat(vs->model_path, &st) == 0 && st.st_size > 0) bytes += (uint64_t)st.st_size;
    if (vs->mmproj_path[0] && stat(vs->mmproj_path, &st) == 0 && st.st_size > 0) bytes += (uint64_t)st.st_size;
    /* File weights + ~1024 MiB KV/compute buffer budget */
    vs->est_vram_mb = (bytes > 0u) ? ((bytes / (1024u * 1024u)) + 1024u) : 6144u;
}

/* Score mmproj precision universally across ANY VLM GGUF: unquantized F16/BF16 > Q8_0 > other. */
static int mmproj_precision_rank(const char *fname) {
    if (!fname) return 0;
    char *low = rosie_utf8_tolower(fname);
    if (!low) return 1;
    int rank = 1;
    if (strstr(low, "f16") || strstr(low, "bf16") || strstr(low, "fp16")) rank = 3;
    else if (strstr(low, "q8_0") || strstr(low, "q8"))                    rank = 2;
    free(low);
    return rank;
}

/* Extract the model stem before quantization suffixes (preserving version dots like "1.5" or "2.5"!).
 * E.g. "UI-Venus-1.5-30B-A3B.i1-IQ4_XS.gguf" -> "UI-Venus-1.5-30B-A3B"
 *      "Qwen3VL-8B-Instruct-Q4_K_M.gguf"     -> "Qwen3VL-8B-Instruct"
 */
static void extract_vlm_model_stem(const char *fname, char *out, size_t cap) {
    if (!fname || !out || cap == 0u) return;
    out[0] = '\0';
    size_t len = strlen(fname);
    if (len > 5u && rosie_str_ieq(fname + len - 5u, ".gguf")) len -= 5u;
    if (len >= cap) len = cap - 1u;
    memcpy(out, fname, len);
    out[len] = '\0';

    /* Strip trailing quant segment after '.' when not a version digit (e.g. ".Q4_K_M", ".i1-IQ4_XS") */
    for (size_t i = 0u; out[i]; i++) {
        if (out[i] == '.' && out[i + 1u] && !g_ascii_isdigit(out[i + 1u])) {
            out[i] = '\0';
            break;
        }
    }
    /* Strip trailing "-Q..." / "-IQ..." / "-F16" / "-BF16" quant tag */
    char *dash = strrchr(out, '-');
    if (dash && dash > out) {
        if (dash[1] == 'Q' || dash[1] == 'q' ||
            strncmp(dash + 1, "IQ", 2) == 0 || strncmp(dash + 1, "iq", 2) == 0 ||
            rosie_str_ieq(dash + 1, "F16") || rosie_str_ieq(dash + 1, "BF16")) {
            *dash = '\0';
        }
    }
}

static size_t common_prefix_ci(const char *a, const char *b) {
    size_t n = 0u;
    while (a[n] && b[n] && g_ascii_tolower(a[n]) == g_ascii_tolower(b[n])) n++;
    return n;
}

static bool find_mmproj_for_file(const char *dir, const char *model_fname,
                                 char *p_out, size_t pcap) {
    if (!dir || !model_fname || !p_out || pcap == 0u) return false;
    p_out[0] = '\0';
    GDir *d2 = g_dir_open(dir, 0, NULL);
    if (!d2) return false;

    char full_stem[96] = "";
    extract_vlm_model_stem(model_fname, full_stem, sizeof(full_stem));
    char short_stem[24] = "";
    size_t ssl = 0u;
    while (full_stem[ssl] && full_stem[ssl] != '-' && ssl + 1u < sizeof(short_stem)) {
        short_stem[ssl] = full_stem[ssl];
        ssl++;
    }
    short_stem[ssl] = '\0';

    int best_score = -1;
    char cur_p[512] = "";
    const char *n2 = NULL;
    while ((n2 = g_dir_read_name(d2)) != NULL) {
        if (!g_str_has_suffix(n2, ".gguf") || strstr(n2, "mmproj") == NULL) continue;
        bool exact_stem = (full_stem[0] && strstr(n2, full_stem) != NULL);
        size_t pref     = common_prefix_ci(full_stem, n2);
        bool short_hit  = (short_stem[0] && strlen(short_stem) >= 4u && strstr(n2, short_stem) != NULL);
        if (!exact_stem && pref < 6u && !short_hit) continue;

        int score = (exact_stem ? 1000 : 0) + (int)pref * 10 + mmproj_precision_rank(n2);
        if (score > best_score) {
            best_score = score;
            snprintf(cur_p, sizeof(cur_p), "%s/%s", dir, n2);
        }
    }
    g_dir_close(d2);
    if (cur_p[0]) {
        rosie_strlcpy(p_out, cur_p, pcap);
        return true;
    }
    return false;
}

static bool find_any_vlm_in_dir(const char *dir, const char *match_substr, bool require_mmproj,
                                char *m_out, size_t mcap, char *p_out, size_t pcap) {
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return false;
    char best_m[512] = "", best_p[512] = "";
    const char *name = NULL;
    while ((name = g_dir_read_name(d)) != NULL) {
        if (!g_str_has_suffix(name, ".gguf") || strstr(name, "mmproj") != NULL) continue;
        if (match_substr && *match_substr && strstr(name, match_substr) == NULL) continue;
        char cur_p[512] = "";
        bool has_p = find_mmproj_for_file(dir, name, cur_p, sizeof(cur_p));
        if (has_p || !require_mmproj) {
            snprintf(best_m, sizeof(best_m), "%s/%s", dir, name);
            rosie_strlcpy(best_p, cur_p, sizeof(best_p));
            break;
        }
    }
    g_dir_close(d);
    if (best_m[0] && (best_p[0] || !require_mmproj)) {
        rosie_strlcpy(m_out, best_m, mcap);
        rosie_strlcpy(p_out, best_p, pcap);
        return true;
    }
    return false;
}

static void resolve_paths_with_spec(RosieVisionSpecialist *vs, const char *spec) {
    vs->available = false;
    vs->model_path[0] = '\0';
    vs->mmproj_path[0] = '\0';

    if (!spec || !*spec || rosie_str_ieq(spec, "off")) return;

    /* 1) Find `rosie-cu-vision-cli` binary */
    const char *home = g_get_home_dir();
    char local_bin[512];
    snprintf(local_bin, sizeof(local_bin), "%s/.local/bin/rosie-cu-vision-cli", home ? home : "");
    const char *cli_cands[] = {
        local_bin,
        "/usr/local/bin/rosie-cu-vision-cli",
        "./build/rosie-cu-vision-cli",
    };
    vs->cli_path[0] = '\0';
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(cli_cands); i++) {
        if (cli_cands[i][0] && access(cli_cands[i], X_OK) == 0) {
            rosie_strlcpy(vs->cli_path, cli_cands[i], sizeof(vs->cli_path));
            break;
        }
    }
    if (!vs->cli_path[0]) return;

    /* 2) Env override takes highest priority (vision specialist role only) */
    if (vs->require_mmproj) {
        const char *em = getenv("ROSIE_VISION_MODEL");
        const char *ep = getenv("ROSIE_VISION_MMPROJ");
        if (em && ep && rosie_fs_exists(em) && rosie_fs_exists(ep)) {
            rosie_strlcpy(vs->model_path, em, sizeof(vs->model_path));
            rosie_strlcpy(vs->mmproj_path, ep, sizeof(vs->mmproj_path));
            vs->available = true;
            update_model_meta(vs);
            return;
        }
    }

    /* 2b) Direct absolute/relative path to any GGUF file (pairs sibling mmproj when present!) */
    if (!rosie_str_ieq(spec, "auto") && strchr(spec, '/') != NULL && rosie_fs_exists(spec)) {
        rosie_strlcpy(vs->model_path, spec, sizeof(vs->model_path));
        const char *sl = strrchr(spec, '/');
        if (sl && sl > spec) {
            char dir[512];
            size_t dlen = (size_t)(sl - spec);
            if (dlen >= sizeof(dir)) dlen = sizeof(dir) - 1u;
            memcpy(dir, spec, dlen);
            dir[dlen] = '\0';
            (void)find_mmproj_for_file(dir, sl + 1, vs->mmproj_path, sizeof(vs->mmproj_path));
        }
        if (vs->mmproj_path[0] || !vs->require_mmproj) {
            vs->available = true;
            update_model_meta(vs);
            return;
        }
    }

    char user_dir[512];
    snprintf(user_dir, sizeof(user_dir), "%s/.local/share/rosie/models", home ? home : "");
    const char *dirs[] = { user_dir, "/mnt/cachy_storage/rosie-models" };

    /* 3) Explicit user-selected model substring/name (model-size agnostic!) */
    if (!rosie_str_ieq(spec, "auto")) {
        for (size_t d = 0; d < ROSIE_ARRAY_LEN(dirs); d++) {
            if (find_any_vlm_in_dir(dirs[d], spec, vs->require_mmproj, vs->model_path, sizeof(vs->model_path),
                                    vs->mmproj_path, sizeof(vs->mmproj_path))) {
                vs->available = true;
                update_model_meta(vs);
                return;
            }
        }
        return; /* Explicit brain/vision model requested but not found -> stay disabled cleanly! */
    }

    /* 4) "auto" discovery:
     *    - Vision Specialist role (`require_mmproj=true`): prefers GUI-tuned specialists first.
     *    - Brain role (`require_mmproj=false`): prefers generalist chat/agent models (Qwen3.5, Ministral, etc.). */
    static const char *const k_vspec_stems[] = {
        "UI-Venus-1.5-8B",
        "KV-Ground-8B",
        "UI-Venus-1.5",
        "GUI-Owl-1.5",
        "Qwen3VL-8B",
    };
    static const char *const k_brain_stems[] = {
        "Qwen3.5-9B",
        "Qwen3.5",
        "Ministral",
        "Gemma-4-12B",
    };
    const char *const *stems = vs->require_mmproj ? k_vspec_stems : k_brain_stems;
    size_t n_stems = vs->require_mmproj ? ROSIE_ARRAY_LEN(k_vspec_stems) : ROSIE_ARRAY_LEN(k_brain_stems);
    for (size_t d = 0; d < ROSIE_ARRAY_LEN(dirs); d++) {
        for (size_t k = 0; k < n_stems; k++) {
            if (find_any_vlm_in_dir(dirs[d], stems[k], vs->require_mmproj, vs->model_path, sizeof(vs->model_path),
                                    vs->mmproj_path, sizeof(vs->mmproj_path))) {
                vs->available = true;
                update_model_meta(vs);
                return;
            }
        }
        if (vs->require_mmproj &&
            find_any_vlm_in_dir(dirs[d], NULL, true, vs->model_path, sizeof(vs->model_path),
                                vs->mmproj_path, sizeof(vs->mmproj_path))) {
            vs->available = true;
            update_model_meta(vs);
            return;
        }
    }
}

static void resolve_paths(RosieVisionSpecialist *vs) {
    resolve_paths_with_spec(vs, "auto");
}

static void vspec_cleanup_ipc_files_locked(const RosieVisionSpecialist *vs) {
    if (!vs || !vs->tmp_dir[0]) return;
    static const char *const k_ipc_files[] = {
        "sys_txt.txt", "usr_txt.txt",
        "img1.rgb", "img2.rgb", "sys.txt", "usr.txt", "sys2.txt", "usr2.txt",
        "img_cont.rgb", "usr_cont.txt",
        "brain_sys.txt", "brain_usr.txt",
        "brain_img.rgb", "brain_vsys.txt", "brain_vusr.txt",
    };
    char path[320];
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_ipc_files); i++) {
        snprintf(path, sizeof(path), "%s/%s", vs->tmp_dir, k_ipc_files[i]);
        (void)unlink(path);
    }
}

/* Bounded, EINTR-safe line reader over `vs->from_fd` using `poll()` with wall-clock deadline.
 * Never blocks forever on a wedged child process and avoids FILE* buffering vs poll() hazards. */
static bool vspec_read_line_timeout(RosieVisionSpecialist *vs,
                                    char *out_buf, size_t out_cap,
                                    int timeout_ms) {
    if (!vs || !out_buf || out_cap == 0u || vs->from_fd < 0) return false;
    out_buf[0] = '\0';
    int64_t deadline = rosie_time_monotonic_us() +
                       (int64_t)(timeout_ms > 0 ? timeout_ms : 60000) * 1000LL;

    for (;;) {
        char *nl = (char *)memchr(vs->rx_buf, '\n', vs->rx_len);
        if (nl) {
            size_t llen = (size_t)(nl - vs->rx_buf);
            size_t cp = (llen < out_cap - 1u) ? llen : (out_cap - 1u);
            memcpy(out_buf, vs->rx_buf, cp);
            out_buf[cp] = '\0';
            size_t rem = vs->rx_len - (llen + 1u);
            if (rem > 0u) memmove(vs->rx_buf, nl + 1, rem);
            vs->rx_len = rem;
            return true;
        }
        int64_t now = rosie_time_monotonic_us();
        if (now >= deadline) return false;
        int rem_ms = (int)((deadline - now + 999LL) / 1000LL);
        if (rem_ms > 500) rem_ms = 500;

        struct pollfd pfd;
        pfd.fd = vs->from_fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, rem_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (pr == 0) continue;
        if (pfd.revents & (POLLIN | POLLHUP)) {
            if (vs->rx_len + 1u >= sizeof(vs->rx_buf)) {
                /* Overlong line without newline -> copy what we have and fail cleanly */
                vs->rx_len = 0u;
                return false;
            }
            ssize_t nr = read(vs->from_fd, vs->rx_buf + vs->rx_len,
                              sizeof(vs->rx_buf) - 1u - vs->rx_len);
            if (nr < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            if (nr == 0) {
                if (vs->rx_len > 0u) {
                    size_t cp = (vs->rx_len < out_cap - 1u) ? vs->rx_len : (out_cap - 1u);
                    memcpy(out_buf, vs->rx_buf, cp);
                    out_buf[cp] = '\0';
                    vs->rx_len = 0u;
                    return true;
                }
                return false;
            }
            vs->rx_len += (size_t)nr;
        } else if (pfd.revents & (POLLERR | POLLNVAL)) {
            return false;
        }
    }
}

static bool vspec_waitpid_bounded(pid_t pid, int max_ms) {
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)max_ms * 1000LL;
    for (;;) {
        int status = 0;
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid || (r < 0 && errno == ECHILD)) return true;
        if (r < 0 && errno == EINTR) continue;
        if (rosie_time_monotonic_us() >= deadline) return false;
        rosie_sleep_ms(10u);
    }
}

static void stop_worker_locked(RosieVisionSpecialist *vs) {
    if (vs->to_child) {
        fprintf(vs->to_child, "QUIT\n");
        fflush(vs->to_child);
        fclose(vs->to_child);
        vs->to_child = NULL;
    }
    if (vs->from_fd >= 0) {
        close(vs->from_fd);
        vs->from_fd = -1;
    }
    vs->rx_len = 0u;
    if (vs->pid > 0) {
        /* Bounded graceful exit -> SIGTERM -> SIGKILL escalation (never hangs shutdown!). */
        if (!vspec_waitpid_bounded(vs->pid, 500)) {
            (void)kill(vs->pid, SIGTERM);
            if (!vspec_waitpid_bounded(vs->pid, 1000)) {
                (void)kill(vs->pid, SIGKILL);
                (void)vspec_waitpid_bounded(vs->pid, 1000);
            }
        }
        vs->pid = -1;
    }
    vspec_cleanup_ipc_files_locked(vs);
}

static bool ensure_worker_locked(RosieVisionSpecialist *vs) {
    if (vs->pid > 0 && vs->to_child && vs->from_fd >= 0) return true;
    if (!vs->available || !vs->tmp_dir[0]) return false;

    /* Format all argv strings BEFORE fork() — ZERO non-async-signal-safe snprintf() in child! */
    char vmax_str[32] = "", gl_str[32] = "", res_str[32] = "", ro_str[8] = "", ctx_str[32] = "";
    snprintf(gl_str,  sizeof(gl_str),  "%d", vs->vision_gpu_layers);
    snprintf(res_str, sizeof(res_str), "%d", vs->vram_reserve_mb > 0 ? vs->vram_reserve_mb : 1024);
    snprintf(ro_str,  sizeof(ro_str),  "%d", vs->ram_offload ? 1 : 0);
    snprintf(ctx_str, sizeof(ctx_str), "%d", vs->n_ctx >= 2048 ? vs->n_ctx : 6144);

    const char *argv[20];
    int ac = 0;
    argv[ac++] = vs->cli_path;
    argv[ac++] = "--model";
    argv[ac++] = vs->model_path;
    argv[ac++] = "--mmproj";
    argv[ac++] = vs->mmproj_path[0] ? vs->mmproj_path : "";
    argv[ac++] = "--ctx";
    argv[ac++] = ctx_str;
    argv[ac++] = "--gpu-layers";
    argv[ac++] = gl_str;
    argv[ac++] = "--ram-offload";
    argv[ac++] = ro_str;
    argv[ac++] = "--vram-reserve-mb";
    argv[ac++] = res_str;
    if (vs->vision_max_tokens > 0) {
        snprintf(vmax_str, sizeof(vmax_str), "%d", vs->vision_max_tokens);
        argv[ac++] = "--vision-max-tokens";
        argv[ac++] = vmax_str;
    }
    argv[ac] = NULL;

    int in_pipe[2], out_pipe[2];
    if (pipe2(in_pipe, O_CLOEXEC) != 0) return false;
    if (pipe2(out_pipe, O_CLOEXEC) != 0) { close(in_pipe[0]); close(in_pipe[1]); return false; }

    pid_t pid = fork();
    if (pid < 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        return false;
    }
    if (pid == 0) {
        (void)dup2(in_pipe[0], STDIN_FILENO);
        (void)dup2(out_pipe[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (devnull >= 0) {
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        long max_fd = sysconf(_SC_OPEN_MAX);
        if (max_fd < 3 || max_fd > 4096) max_fd = 1024;
        for (int fd = 3; fd < (int)max_fd; fd++) {
            close(fd);
        }
        execv(vs->cli_path, (char *const *)argv);
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);
    vs->pid     = pid;
    vs->from_fd = out_pipe[0];
    vs->rx_len  = 0u;
    vs->to_child = fdopen(in_pipe[1], "w");
    if (!vs->to_child) {
        /* Close raw in_pipe[1] explicitly on fdopen failure so it never leaks! */
        close(in_pipe[1]);
        stop_worker_locked(vs);
        return false;
    }

    char line[512] = "";
    if (!vspec_read_line_timeout(vs, line, sizeof(line), 60000) ||
        strstr(line, "\"ready\":true") == NULL) {
        fprintf(stderr, "rosie-%s: worker failed to start (%s)\n",
                vs->role_tag[0] ? vs->role_tag : "vision", line);
        fflush(stderr);
        stop_worker_locked(vs);
        return false;
    }
    fprintf(stderr, "rosie-%s: worker ready (%s, vision=%s, est=%llu MiB)\n",
            vs->role_tag[0] ? vs->role_tag : "vision", vs->model_name,
            vs->mmproj_path[0] ? "on" : "off", (unsigned long long)vs->est_vram_mb);
    fflush(stderr);
    return true;
}

static bool write_bin_file(const char *path, const void *data, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "wb");
    if (!f) {
        close(fd);
        return false;
    }
    bool ok = (len == 0u || fwrite(data, 1u, len, f) == len);
    if (fclose(f) != 0) ok = false;
    return ok;
}

static bool parse_worker_text_json(RosieVisionSpecialist *vs, const char *json_line,
                                   char *text_out, size_t text_cap) {
    if (vs) {
        vs->has_last_meta = false;
        vs->last_meta = (RosieCuVisionMeta){ -1.0, -1.0, -1.0, 0u };
    }
    if (!json_line || !text_out || text_cap == 0) return false;
    text_out[0] = '\0';
    g_autoptr(JsonParser) p = json_parser_new();
    if (!json_parser_load_from_data(p, json_line, -1, NULL)) return false;
    JsonNode *root = json_parser_get_root(p);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return false;
    JsonObject *obj = json_node_get_object(root);
    if (json_object_has_member(obj, "ok") && !json_object_get_boolean_member(obj, "ok")) {
        return false;
    }
    if (!json_object_has_member(obj, "text")) return false;
    const char *t = json_object_get_string_member(obj, "text");
    if (!t) return false;
    rosie_strlcpy(text_out, t, text_cap);
    if (vs && json_object_has_member(obj, "coord_tokens")) {
        gint64 ct = json_object_get_int_member(obj, "coord_tokens");
        if (ct > 0) {
            vs->last_meta.coord_tokens      = (size_t)ct;
            vs->last_meta.coord_entropy     = json_object_has_member(obj, "coord_entropy")
                ? json_object_get_double_member(obj, "coord_entropy") : -1.0;
            vs->last_meta.coord_max_entropy = json_object_has_member(obj, "coord_max_entropy")
                ? json_object_get_double_member(obj, "coord_max_entropy") : -1.0;
            vs->last_meta.coord_min_margin  = json_object_has_member(obj, "coord_min_margin")
                ? json_object_get_double_member(obj, "coord_min_margin") : -1.0;
            vs->has_last_meta = true;
        }
    }
    return true;
}

static bool worker_ask_text_locked(RosieVisionSpecialist *vs,
                                   const char *sys_p, const char *usr_p, int max_tok,
                                   char *text_out, size_t text_cap) {
    char p_sys[320], p_usr[320];
    snprintf(p_sys, sizeof(p_sys), "%s/sys_txt.txt", vs->tmp_dir);
    snprintf(p_usr, sizeof(p_usr), "%s/usr_txt.txt", vs->tmp_dir);
    if (!write_bin_file(p_sys, sys_p, strlen(sys_p)) ||
        !write_bin_file(p_usr, usr_p, strlen(usr_p))) {
        (void)unlink(p_sys);
        (void)unlink(p_usr);
        return false;
    }
    fprintf(vs->to_child, "TEXT %d %s %s\n", max_tok, p_sys, p_usr);
    fflush(vs->to_child);

    char line[2048] = "";
    bool got = vspec_read_line_timeout(vs, line, sizeof(line), 60000);
    (void)unlink(p_sys);
    (void)unlink(p_usr);
    if (!got) {
        stop_worker_locked(vs);
        return false;
    }
    /* Pass NULL for vs so text routing never overwrites vision coordinate logit telemetry! */
    return parse_worker_text_json(NULL, line, text_out, text_cap);
}

static bool worker_ask1_locked(RosieVisionSpecialist *vs,
                               const uint8_t *rgb, int32_t w, int32_t h,
                               const char *sys_p, const char *usr_p, int max_tok,
                               char *text_out, size_t text_cap) {
    char p_img[320], p_sys[320], p_usr[320];
    snprintf(p_img, sizeof(p_img), "%s/img1.rgb", vs->tmp_dir);
    snprintf(p_sys, sizeof(p_sys), "%s/sys.txt", vs->tmp_dir);
    snprintf(p_usr, sizeof(p_usr), "%s/usr.txt", vs->tmp_dir);
    if (!write_bin_file(p_img, rgb, (size_t)w * (size_t)h * 3u) ||
        !write_bin_file(p_sys, sys_p, strlen(sys_p)) ||
        !write_bin_file(p_usr, usr_p, strlen(usr_p))) {
        (void)unlink(p_img);
        (void)unlink(p_sys);
        (void)unlink(p_usr);
        return false;
    }
    fprintf(vs->to_child, "VISION %d %d %d %s %s %s\n", w, h, max_tok, p_img, p_sys, p_usr);
    fflush(vs->to_child);

    char line[2048] = "";
    bool got = vspec_read_line_timeout(vs, line, sizeof(line), 60000);
    (void)unlink(p_img);
    (void)unlink(p_sys);
    (void)unlink(p_usr);
    if (!got) {
        stop_worker_locked(vs);
        return false;
    }
    return parse_worker_text_json(vs, line, text_out, text_cap);
}

static bool worker_ask2_locked(RosieVisionSpecialist *vs,
                               const uint8_t *rgb1, int32_t w1, int32_t h1,
                               const uint8_t *rgb2, int32_t w2, int32_t h2,
                               const char *sys_p, const char *usr_p, int max_tok,
                               char *text_out, size_t text_cap) {
    char p_i1[320], p_i2[320], p_sys[320], p_usr[320];
    snprintf(p_i1, sizeof(p_i1), "%s/img1.rgb", vs->tmp_dir);
    snprintf(p_i2, sizeof(p_i2), "%s/img2.rgb", vs->tmp_dir);
    snprintf(p_sys, sizeof(p_sys), "%s/sys2.txt", vs->tmp_dir);
    snprintf(p_usr, sizeof(p_usr), "%s/usr2.txt", vs->tmp_dir);
    if (!write_bin_file(p_i1, rgb1, (size_t)w1 * (size_t)h1 * 3u) ||
        !write_bin_file(p_i2, rgb2, (size_t)w2 * (size_t)h2 * 3u) ||
        !write_bin_file(p_sys, sys_p, strlen(sys_p)) ||
        !write_bin_file(p_usr, usr_p, strlen(usr_p))) {
        (void)unlink(p_i1);
        (void)unlink(p_i2);
        (void)unlink(p_sys);
        (void)unlink(p_usr);
        return false;
    }
    fprintf(vs->to_child, "VISION2 %d %d %s %d %d %s %d %s %s\n",
            w1, h1, p_i1, w2, h2, p_i2, max_tok, p_sys, p_usr);
    fflush(vs->to_child);

    char line[2048] = "";
    bool got = vspec_read_line_timeout(vs, line, sizeof(line), 60000);
    (void)unlink(p_i1);
    (void)unlink(p_i2);
    (void)unlink(p_sys);
    (void)unlink(p_usr);
    if (!got) {
        stop_worker_locked(vs);
        return false;
    }
    return parse_worker_text_json(vs, line, text_out, text_cap);
}

static bool worker_ask_cont_locked(RosieVisionSpecialist *vs,
                                   const uint8_t *rgb, int32_t w, int32_t h,
                                   const char *usr_p, int max_tok,
                                   char *text_out, size_t text_cap) {
    char p_img[320], p_usr[320];
    snprintf(p_img, sizeof(p_img), "%s/img_cont.rgb", vs->tmp_dir);
    snprintf(p_usr, sizeof(p_usr), "%s/usr_cont.txt", vs->tmp_dir);
    if (!write_bin_file(p_img, rgb, (size_t)w * (size_t)h * 3u) ||
        !write_bin_file(p_usr, usr_p, strlen(usr_p))) {
        (void)unlink(p_img);
        (void)unlink(p_usr);
        return false;
    }
    fprintf(vs->to_child, "VISION_CONT %d %d %d %s %s\n", w, h, max_tok, p_img, p_usr);
    fflush(vs->to_child);

    char line[2048] = "";
    bool got = vspec_read_line_timeout(vs, line, sizeof(line), 60000);
    (void)unlink(p_img);
    (void)unlink(p_usr);
    if (!got) {
        stop_worker_locked(vs);
        return false;
    }
    return parse_worker_text_json(vs, line, text_out, text_cap);
}

static size_t worker_propose_locked(RosieVisionSpecialist *vs,
                                    size_t max_proposals, int max_tok,
                                    char (*out_bufs)[256]) {
    if (!vs || !out_bufs || max_proposals == 0u || !vs->to_child || vs->from_fd < 0) return 0u;
    fprintf(vs->to_child, "VISION_PROPOSE %zu %d\n", max_proposals, max_tok);
    fflush(vs->to_child);

    char line[4096] = "";
    if (!vspec_read_line_timeout(vs, line, sizeof(line), 60000)) {
        stop_worker_locked(vs);
        return 0u;
    }
    g_autoptr(JsonParser) p = json_parser_new();
    if (!json_parser_load_from_data(p, line, -1, NULL)) return 0u;
    JsonNode *root = json_parser_get_root(p);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return 0u;
    JsonObject *obj = json_node_get_object(root);
    if (!json_object_has_member(obj, "proposals")) return 0u;
    JsonArray *arr = json_object_get_array_member(obj, "proposals");
    if (!arr) return 0u;
    guint len = json_array_get_length(arr);
    size_t n = 0u;
    for (guint i = 0; i < len && n < max_proposals; i++) {
        const char *s = json_array_get_string_element(arr, i);
        if (s && *s) {
            rosie_strlcpy(out_bufs[n++], s, 256u);
        }
    }
    return n;
}

/* Vision backend vtable adapters delegating to the persistent CLI worker (caller holds vs->mu). */
static bool spec_be_ask1(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                         const char *sys_p, const char *usr_p, int max_tok,
                         char *out, size_t out_cap) {
    return worker_ask1_locked((RosieVisionSpecialist *)ctx, rgb, w, h, sys_p, usr_p, max_tok, out, out_cap);
}

static bool spec_be_ask2(void *ctx,
                         const uint8_t *rgb1, int32_t w1, int32_t h1,
                         const uint8_t *rgb2, int32_t w2, int32_t h2,
                         const char *sys_p, const char *usr_p, int max_tok,
                         char *out, size_t out_cap) {
    return worker_ask2_locked((RosieVisionSpecialist *)ctx,
                              rgb1, w1, h1, rgb2, w2, h2, sys_p, usr_p, max_tok, out, out_cap);
}

static bool spec_be_ask_cont(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                             const char *usr_p, int max_tok,
                             char *out, size_t out_cap) {
    return worker_ask_cont_locked((RosieVisionSpecialist *)ctx, rgb, w, h, usr_p, max_tok, out, out_cap);
}

static size_t spec_be_propose(void *ctx, size_t max_proposals, int max_tok, char (*out_bufs)[256]) {
    return worker_propose_locked((RosieVisionSpecialist *)ctx, max_proposals, max_tok, out_bufs);
}

static bool spec_be_get_meta(void *ctx, RosieCuVisionMeta *meta_out) {
    RosieVisionSpecialist *vs = (RosieVisionSpecialist *)ctx;
    if (!vs || !meta_out || !vs->has_last_meta) return false;
    *meta_out = vs->last_meta;
    return true;
}

static bool spec_be_expand_prior(void *ctx, const char *instruction, char *hint_out, size_t hint_cap) {
    RosieVisionSpecialist *vs = (RosieVisionSpecialist *)ctx;
    if (!vs || !vs->prior_cb) return false;
    return vs->prior_cb(vs->prior_ud, instruction, hint_out, hint_cap);
}

static void sanitize_cue_phrase(char *s) {
    if (!s) return;
    for (char *p = s; *p; p++) {
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
        else if (*p == '"' || *p == '`') *p = ' ';
    }
    rosie_str_trim_inplace(s);
    /* Reject JSON / raw coordinate dumps so a malformed cue never pollutes Stage-1 */
    if (s[0] == '{' || s[0] == '[' || strstr(s, "box_2d") != NULL) {
        s[0] = '\0';
    }
}

static bool spec_be_expand_prior_img(void *ctx,
                                     const uint8_t *rgb, int32_t w, int32_t h,
                                     const char *instruction,
                                     char *hint_out, size_t hint_cap) {
    RosieVisionSpecialist *vs = (RosieVisionSpecialist *)ctx;
    if (!vs || !rgb || w <= 0 || h <= 0 || !instruction || !hint_out || hint_cap < 8u) return false;
    hint_out[0] = '\0';
    if (vs->prior_img_cb) {
        if (vs->prior_img_cb(vs->prior_img_ud, rgb, w, h, instruction, hint_out, hint_cap)) {
            sanitize_cue_phrase(hint_out);
            return hint_out[0] != '\0';
        }
        return false;
    }
    /* Universal zero-extra-VRAM fallback: ask the active VLM worker itself for a short visual cue! */
    static const char *const k_sys_cue =
        "You are a UI visual assistant. Given a screenshot and a user request, name the exact visible "
        "text label, icon glyph, or visual feature of the target control on screen. "
        "Reply ONLY with a concise phrase (max 8 words), plain text, NO coordinates and NO JSON.";
    char usr_cue[512];
    snprintf(usr_cue, sizeof(usr_cue),
             "What visible UI label or icon on this screenshot matches: %s", instruction);
    char raw_cue[256] = "";
    if (!worker_ask1_locked(vs, rgb, w, h, k_sys_cue, usr_cue, 28, raw_cue, sizeof(raw_cue))) {
        return false;
    }
    sanitize_cue_phrase(raw_cue);
    if (!raw_cue[0]) return false;
    rosie_strlcpy(hint_out, raw_cue, hint_cap);
    return true;
}

static bool spec_be_route_geometry(void *ctx,
                                   const char *sys_prompt,
                                   const char *instruction,
                                   char *plan_json_out, size_t out_cap) {
    RosieVisionSpecialist *vs = (RosieVisionSpecialist *)ctx;
    if (!vs || !sys_prompt || !instruction || !plan_json_out || out_cap < 16u) return false;
    if (vs->geom_router_cb) {
        return vs->geom_router_cb(vs->geom_router_ud, sys_prompt, instruction, plan_json_out, out_cap);
    }
    /* Universal zero-extra-VRAM fallback: reuse the active VLM worker's cached-prefix TEXT engine! */
    return worker_ask_text_locked(vs, sys_prompt, instruction, 72, plan_json_out, out_cap);
}

static size_t spec_be_propose_text(void *ctx,
                                   const uint8_t *screen_rgb, int32_t W, int32_t H,
                                   const char *instruction,
                                   float *xs_out, float *ys_out, size_t max_out) {
    RosieVisionSpecialist *vs = (RosieVisionSpecialist *)ctx;
    if (!vs || !vs->text_prop_cb) return 0u;
    return vs->text_prop_cb(vs->text_prop_ud, screen_rgb, W, H, instruction, xs_out, ys_out, max_out);
}

static size_t spec_be_find_text_anchors(void *ctx,
                                        const uint8_t *screen_rgb, int32_t W, int32_t H,
                                        const char *instruction,
                                        RosieCuTextAnchor *anchors_out, size_t max_out) {
    RosieVisionSpecialist *vs = (RosieVisionSpecialist *)ctx;
    if (!vs || !vs->text_anchors_cb) return 0u;
    return vs->text_anchors_cb(vs->text_anchors_ud, screen_rgb, W, H, instruction, anchors_out, max_out);
}

/* ---------- Public API ---------- */

RosieVisionSpecialist *rosie_vision_specialist_new_for_role(const char *role_tag,
                                                            int n_ctx,
                                                            bool require_mmproj) {
    RosieVisionSpecialist *vs = (RosieVisionSpecialist *)calloc(1u, sizeof(*vs));
    if (!vs) return NULL;
    vs->pid                 = -1;
    vs->from_fd             = -1;
    vs->require_mmproj      = require_mmproj;
    vs->n_ctx               = (n_ctx >= 2048) ? n_ctx : 6144;
    rosie_strlcpy(vs->role_tag, (role_tag && *role_tag) ? role_tag : "vspec", sizeof(vs->role_tag));
    vs->vision_gpu_layers   = ROSIE_GPU_LAYERS_AUTO;
    vs->vram_reserve_mb     = 1024;
    vs->ram_offload         = true;
    vs->vision_max_side     = 2560;
    vs->vision_max_tokens   = 0;
    vs->enable_entropy_gate = true;
    vs->enable_cascade      = true;
    vs->enable_ocr_propose  = true;
    vs->enable_ocr_anchor   = true;
    vs->enable_4k_quadrants = true;
    vs->enable_micro_zoom   = true;
    vs->enable_geom_router  = true;
    vs->enable_foveal_kv    = false;
    vs->enable_beam_search  = false;
    vs->enable_backtrack    = false;
    vs->enable_prior_expand = true;
    pthread_mutex_init(&vs->mu, NULL);
    const char *rt = g_get_user_runtime_dir();
    if (rt && *rt) {
        snprintf(vs->tmp_dir, sizeof(vs->tmp_dir), "%s/rosie-%s", rt, vs->role_tag);
    } else {
        snprintf(vs->tmp_dir, sizeof(vs->tmp_dir), "/tmp/rosie-%s-%lu",
                 vs->role_tag, (unsigned long)getuid());
    }
    (void)g_mkdir_with_parents(vs->tmp_dir, 0700);
    struct stat dst;
    if (lstat(vs->tmp_dir, &dst) != 0 || !S_ISDIR(dst.st_mode) || dst.st_uid != getuid()) {
        vs->tmp_dir[0] = '\0';
        vs->available = false;
    } else {
        (void)chmod(vs->tmp_dir, 0700);
        if (require_mmproj) resolve_paths(vs);
    }
    return vs;
}

RosieVisionSpecialist *rosie_vision_specialist_new(void) {
    return rosie_vision_specialist_new_for_role("vspec", 6144, true);
}

void rosie_vision_specialist_configure_brain(RosieVisionSpecialist *vs, const RosieConfig *cfg) {
    if (!vs || !cfg) return;
    pthread_mutex_lock(&vs->mu);
    int want_ctx = (cfg->agent_brain_ctx >= 2048) ? cfg->agent_brain_ctx : 8192;
    int want_res = (cfg->llm_vram_reserve_mb >= 256) ? cfg->llm_vram_reserve_mb : 1024;
    bool worker_restart = (vs->n_ctx             != want_ctx ||
                           vs->vision_gpu_layers != cfg->agent_brain_gpu_layers ||
                           vs->vram_reserve_mb   != want_res ||
                           vs->ram_offload       != cfg->llm_ram_offload);
    vs->n_ctx             = want_ctx;
    vs->vision_gpu_layers = cfg->agent_brain_gpu_layers;
    vs->vram_reserve_mb   = want_res;
    vs->ram_offload       = cfg->llm_ram_offload;
    if (worker_restart) stop_worker_locked(vs);
    pthread_mutex_unlock(&vs->mu);
}

void rosie_vision_specialist_configure(RosieVisionSpecialist *vs, const RosieConfig *cfg) {
    if (!vs || !cfg) return;
    pthread_mutex_lock(&vs->mu);
    bool worker_restart = (vs->vision_max_tokens != cfg->agent_vision_max_tokens ||
                           vs->vision_gpu_layers != cfg->agent_vision_gpu_layers ||
                           vs->vram_reserve_mb   != cfg->llm_vram_reserve_mb ||
                           vs->ram_offload       != cfg->llm_ram_offload);
    vs->vision_gpu_layers   = cfg->agent_vision_gpu_layers;
    vs->vram_reserve_mb     = (cfg->llm_vram_reserve_mb >= 256) ? cfg->llm_vram_reserve_mb : 1024;
    vs->ram_offload         = cfg->llm_ram_offload;
    vs->vision_max_side     = (cfg->agent_vision_max_side > 0) ? cfg->agent_vision_max_side : 2560;
    vs->vision_max_tokens   = cfg->agent_vision_max_tokens;
    vs->enable_entropy_gate = cfg->agent_vision_entropy_gate;
    vs->enable_cascade      = cfg->agent_vision_cascade;
    vs->enable_ocr_propose  = cfg->agent_vision_ocr_propose;
    vs->enable_ocr_anchor   = cfg->agent_vision_ocr_anchor;
    vs->enable_4k_quadrants = cfg->agent_vision_4k_quadrants;
    vs->enable_micro_zoom   = cfg->agent_vision_micro_zoom;
    vs->enable_geom_router  = cfg->agent_vision_geom_router;
    vs->enable_foveal_kv    = cfg->agent_vision_foveal_kv;
    vs->enable_beam_search  = cfg->agent_vision_beam_search;
    vs->enable_backtrack    = cfg->agent_vision_backtrack;
    vs->enable_prior_expand = cfg->agent_vision_prior_expand;
    if (worker_restart) stop_worker_locked(vs);
    pthread_mutex_unlock(&vs->mu);
}

void rosie_vision_specialist_set_prior_expander(RosieVisionSpecialist *vs,
                                                RosieVisionPriorExpandFn cb,
                                                void *userdata) {
    if (!vs) return;
    pthread_mutex_lock(&vs->mu);
    vs->prior_cb = cb;
    vs->prior_ud = userdata;
    pthread_mutex_unlock(&vs->mu);
}

void rosie_vision_specialist_set_prior_img_expander(RosieVisionSpecialist *vs,
                                                    RosieVisionPriorImgExpandFn cb,
                                                    void *userdata) {
    if (!vs) return;
    pthread_mutex_lock(&vs->mu);
    vs->prior_img_cb = cb;
    vs->prior_img_ud = userdata;
    pthread_mutex_unlock(&vs->mu);
}

void rosie_vision_specialist_set_geom_router(RosieVisionSpecialist *vs,
                                             RosieVisionGeomRouterFn cb,
                                             void *userdata) {
    if (!vs) return;
    pthread_mutex_lock(&vs->mu);
    vs->geom_router_cb = cb;
    vs->geom_router_ud = userdata;
    pthread_mutex_unlock(&vs->mu);
}

void rosie_vision_specialist_set_text_proposer(RosieVisionSpecialist *vs,
                                               RosieVisionTextProposeFn cb,
                                               void *userdata) {
    if (!vs) return;
    pthread_mutex_lock(&vs->mu);
    vs->text_prop_cb = cb;
    vs->text_prop_ud = userdata;
    pthread_mutex_unlock(&vs->mu);
}

void rosie_vision_specialist_set_text_anchors(RosieVisionSpecialist *vs,
                                              RosieVisionTextAnchorsFn cb,
                                              void *userdata) {
    if (!vs) return;
    pthread_mutex_lock(&vs->mu);
    vs->text_anchors_cb = cb;
    vs->text_anchors_ud = userdata;
    pthread_mutex_unlock(&vs->mu);
}

void rosie_vision_specialist_free(RosieVisionSpecialist *vs) {
    if (!vs) return;
    pthread_mutex_lock(&vs->mu);
    stop_worker_locked(vs);
    vspec_cleanup_ipc_files_locked(vs);
    pthread_mutex_unlock(&vs->mu);
    pthread_mutex_destroy(&vs->mu);
    free(vs);
}

bool rosie_vision_specialist_available(const RosieVisionSpecialist *vs) {
    if (!vs) return false;
    pthread_mutex_lock((pthread_mutex_t *)&vs->mu);
    bool avail = vs->available;
    pthread_mutex_unlock((pthread_mutex_t *)&vs->mu);
    return avail;
}

bool rosie_vision_specialist_is_loaded(const RosieVisionSpecialist *vs) {
    if (!vs) return false;
    pthread_mutex_lock((pthread_mutex_t *)&vs->mu);
    bool loaded = (vs->pid > 0 && vs->to_child != NULL && vs->from_fd >= 0);
    pthread_mutex_unlock((pthread_mutex_t *)&vs->mu);
    return loaded;
}

bool rosie_vision_specialist_has_vision(const RosieVisionSpecialist *vs) {
    if (!vs) return false;
    pthread_mutex_lock((pthread_mutex_t *)&vs->mu);
    bool has_vis = (vs->available && vs->mmproj_path[0] != '\0');
    pthread_mutex_unlock((pthread_mutex_t *)&vs->mu);
    return has_vis;
}

uint64_t rosie_vision_specialist_est_vram_mb(const RosieVisionSpecialist *vs) {
    if (!vs) return 0u;
    pthread_mutex_lock((pthread_mutex_t *)&vs->mu);
    uint64_t mb = vs->available ? vs->est_vram_mb : 0u;
    pthread_mutex_unlock((pthread_mutex_t *)&vs->mu);
    return mb;
}

const char *rosie_vision_specialist_model_name(const RosieVisionSpecialist *vs) {
    static _Thread_local char tl_name[128];
    tl_name[0] = '\0';
    if (!vs) return "";
    pthread_mutex_lock((pthread_mutex_t *)&vs->mu);
    rosie_strlcpy(tl_name, vs->model_name, sizeof(tl_name));
    pthread_mutex_unlock((pthread_mutex_t *)&vs->mu);
    return tl_name;
}

static bool parse_worker_partial_json(const char *json_line, char *text_out, size_t text_cap) {
    if (!json_line || !text_out || text_cap == 0u) return false;
    if (strstr(json_line, "\"partial\":true") == NULL) return false;
    text_out[0] = '\0';
    g_autoptr(JsonParser) p = json_parser_new();
    if (!json_parser_load_from_data(p, json_line, -1, NULL)) return false;
    JsonNode *root = json_parser_get_root(p);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return false;
    JsonObject *obj = json_node_get_object(root);
    if (!json_object_has_member(obj, "partial") || !json_object_get_boolean_member(obj, "partial")) {
        return false;
    }
    if (!json_object_has_member(obj, "text")) return false;
    const char *t = json_object_get_string_member(obj, "text");
    if (!t) return false;
    rosie_strlcpy(text_out, t, text_cap);
    return true;
}

bool rosie_vision_specialist_ask_text_stream(RosieVisionSpecialist *vs,
                                             const char *sys_prompt,
                                             const char *user_prompt,
                                             float temperature,
                                             int max_tokens,
                                             bool allow_thinking,
                                             RosieVisionStreamCb on_partial,
                                             void *userdata,
                                             char *out_buf,
                                             size_t out_cap) {
    if (!vs || !sys_prompt || !user_prompt || !out_buf || out_cap == 0u) return false;
    out_buf[0] = '\0';
    pthread_mutex_lock(&vs->mu);
    if (!ensure_worker_locked(vs)) {
        pthread_mutex_unlock(&vs->mu);
        return false;
    }
    char p_sys[320], p_usr[320];
    snprintf(p_sys, sizeof(p_sys), "%s/brain_sys.txt", vs->tmp_dir);
    snprintf(p_usr, sizeof(p_usr), "%s/brain_usr.txt", vs->tmp_dir);
    if (!write_bin_file(p_sys, sys_prompt, strlen(sys_prompt)) ||
        !write_bin_file(p_usr, user_prompt, strlen(user_prompt))) {
        (void)unlink(p_sys);
        (void)unlink(p_usr);
        pthread_mutex_unlock(&vs->mu);
        return false;
    }
    int tx100 = (temperature > 0.0f) ? (int)(temperature * 100.0f + 0.5f) : 0;
    int mt = (max_tokens > 0) ? max_tokens : 440;
    fprintf(vs->to_child, "%s %d %d %d %s %s\n",
            on_partial ? "TEXT_STREAM" : "TEXT_EX",
            mt, tx100, allow_thinking ? 1 : 0, p_sys, p_usr);
    fflush(vs->to_child);

    char *line = (char *)malloc(16384u);
    bool ok = false;
    char pbuf[2048];
    if (line) {
        for (;;) {
            if (!vspec_read_line_timeout(vs, line, 16384u, 120000)) {
                stop_worker_locked(vs);
                break;
            }
            if (on_partial && parse_worker_partial_json(line, pbuf, sizeof(pbuf))) {
                on_partial(pbuf, userdata);
                continue;
            }
            ok = parse_worker_text_json(NULL, line, out_buf, out_cap) && out_buf[0] != '\0';
            break;
        }
    }
    (void)unlink(p_sys);
    (void)unlink(p_usr);
    free(line);
    pthread_mutex_unlock(&vs->mu);
    return ok;
}

bool rosie_vision_specialist_ask_text(RosieVisionSpecialist *vs,
                                      const char *sys_prompt,
                                      const char *user_prompt,
                                      float temperature,
                                      int max_tokens,
                                      bool allow_thinking,
                                      char *out_buf,
                                      size_t out_cap) {
    return rosie_vision_specialist_ask_text_stream(
        vs, sys_prompt, user_prompt, temperature, max_tokens, allow_thinking,
        NULL, NULL, out_buf, out_cap
    );
}

bool rosie_vision_specialist_ask_vision(RosieVisionSpecialist *vs,
                                        const uint8_t *rgb,
                                        int32_t w,
                                        int32_t h,
                                        const char *sys_prompt,
                                        const char *user_prompt,
                                        float temperature,
                                        int max_tokens,
                                        bool allow_thinking,
                                        char *out_buf,
                                        size_t out_cap) {
    if (!vs || !rgb || w <= 0 || h <= 0 || !sys_prompt || !user_prompt || !out_buf || out_cap == 0u) {
        return false;
    }
    out_buf[0] = '\0';
    pthread_mutex_lock(&vs->mu);
    if (!vs->mmproj_path[0] || !ensure_worker_locked(vs)) {
        pthread_mutex_unlock(&vs->mu);
        return false;
    }
    char p_img[320], p_sys[320], p_usr[320];
    snprintf(p_img, sizeof(p_img), "%s/brain_img.rgb", vs->tmp_dir);
    snprintf(p_sys, sizeof(p_sys), "%s/brain_vsys.txt", vs->tmp_dir);
    snprintf(p_usr, sizeof(p_usr), "%s/brain_vusr.txt", vs->tmp_dir);
    if (!write_bin_file(p_img, rgb, (size_t)w * (size_t)h * 3u) ||
        !write_bin_file(p_sys, sys_prompt, strlen(sys_prompt)) ||
        !write_bin_file(p_usr, user_prompt, strlen(user_prompt))) {
        (void)unlink(p_img);
        (void)unlink(p_sys);
        (void)unlink(p_usr);
        pthread_mutex_unlock(&vs->mu);
        return false;
    }
    int tx100 = (temperature > 0.0f) ? (int)(temperature * 100.0f + 0.5f) : 0;
    int mt = (max_tokens > 0) ? max_tokens : 380;
    fprintf(vs->to_child, "VISION_EX %d %d %d %d %d %s %s %s\n",
            w, h, mt, tx100, allow_thinking ? 1 : 0, p_img, p_sys, p_usr);
    fflush(vs->to_child);

    char *line = (char *)malloc(16384u);
    bool got = (line != NULL && vspec_read_line_timeout(vs, line, 16384u, 120000));
    (void)unlink(p_img);
    (void)unlink(p_sys);
    (void)unlink(p_usr);
    bool ok = false;
    if (!got) {
        stop_worker_locked(vs);
    } else {
        ok = parse_worker_text_json(NULL, line, out_buf, out_cap) && out_buf[0] != '\0';
    }
    free(line);
    pthread_mutex_unlock(&vs->mu);
    return ok;
}

void rosie_vision_specialist_select(RosieVisionSpecialist *vs, const char *model_spec) {
    if (!vs) return;
    pthread_mutex_lock(&vs->mu);
    stop_worker_locked(vs);
    resolve_paths_with_spec(vs, model_spec ? model_spec : "auto");
    pthread_mutex_unlock(&vs->mu);
}

void rosie_vision_specialist_unload(RosieVisionSpecialist *vs) {
    if (!vs) return;
    pthread_mutex_lock(&vs->mu);
    stop_worker_locked(vs);
    pthread_mutex_unlock(&vs->mu);
}

bool rosie_vision_specialist_ground_ex(RosieVisionSpecialist *vs,
                                       const uint8_t *rgb, int32_t W, int32_t H,
                                       const char *instruction,
                                       int32_t *x_out, int32_t *y_out,
                                       char *mode_out, size_t mode_cap,
                                       RosieGroundResult *detail_out) {
    if (detail_out) memset(detail_out, 0, sizeof(*detail_out));
    if (!vs || !rgb || W <= 0 || H <= 0 || !instruction || !*instruction || !x_out || !y_out) {
        return false;
    }
    if (mode_out && mode_cap > 0) rosie_strlcpy(mode_out, "fail", mode_cap);

    pthread_mutex_lock(&vs->mu);
    if (!ensure_worker_locked(vs)) {
        pthread_mutex_unlock(&vs->mu);
        return false;
    }

    const RosieCuVisionBackend vbe = {
        .name                    = vs->model_name,
        .ask_vision              = spec_be_ask1,
        .ask_vision_pair         = spec_be_ask2,
        .ask_vision_continue     = spec_be_ask_cont,
        .ask_vision_proposals    = spec_be_propose,
        .get_last_meta           = spec_be_get_meta,
        .expand_visual_prior     = vs->prior_cb ? spec_be_expand_prior : NULL,
        .expand_visual_prior_img = spec_be_expand_prior_img,
        .route_geometry          = spec_be_route_geometry,
        .propose_text_candidates = vs->text_prop_cb ? spec_be_propose_text : NULL,
        .find_text_anchors       = vs->text_anchors_cb ? spec_be_find_text_anchors : NULL,
    };

    RosieCuGroundSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.yx_box_order        = vs->yx_box_order;
    spec.max_stage1_side     = (vs->vision_max_side > 0) ? vs->vision_max_side : 2560;
    spec.enable_entropy_gate = vs->enable_entropy_gate;
    spec.enable_cascade      = vs->enable_cascade;
    spec.enable_ocr_propose  = vs->enable_ocr_propose;
    spec.enable_ocr_anchor   = vs->enable_ocr_anchor;
    spec.enable_4k_quadrants = vs->enable_4k_quadrants;
    spec.enable_micro_zoom   = vs->enable_micro_zoom;
    spec.enable_geom_router  = vs->enable_geom_router;
    spec.enable_foveal_kv    = vs->enable_foveal_kv;
    spec.enable_beam_search  = vs->enable_beam_search;
    spec.enable_backtrack    = vs->enable_backtrack;
    spec.enable_parallax     = true;
    spec.enable_prior_expand = vs->enable_prior_expand;

    const char *raw_env = getenv("ROSIE_VISION_RAW");
    if (raw_env && (*raw_env == '1' || *raw_env == 't' || *raw_env == 'T')) {
        spec.raw_single_pass = true;
    }
    const char *s1_env = getenv("ROSIE_VISION_MAX_SIDE");
    if (s1_env && atoi(s1_env) >= 640) {
        spec.max_stage1_side = atoi(s1_env);
    }

    RosieGroundResult gr = rosie_cu_ground_multiscale(&vbe, vs, rgb, W, H, instruction, &spec);
    if (detail_out) *detail_out = gr;
    if (mode_out && mode_cap > 0) {
        rosie_strlcpy(mode_out, rosie_cu_ground_mode_name(gr.mode), mode_cap);
    }
    if (!gr.ok || gr.target_absent) {
        pthread_mutex_unlock(&vs->mu);
        return false;
    }

    *x_out = (int32_t)(gr.px + 0.5f);
    *y_out = (int32_t)(gr.py + 0.5f);
    pthread_mutex_unlock(&vs->mu);
    return true;
}

bool rosie_vision_specialist_ground(RosieVisionSpecialist *vs,
                                    const uint8_t *rgb, int32_t W, int32_t H,
                                    const char *instruction,
                                    int32_t *x_out, int32_t *y_out,
                                    char *mode_out, size_t mode_cap) {
    return rosie_vision_specialist_ground_ex(vs, rgb, W, H, instruction, x_out, y_out, mode_out, mode_cap, NULL);
}
