/* Pure-C17 On-Demand Vision Grounding Specialist (`UI-Venus-1.5-8B` / `Qwen3-VL-8B`)
 * implementing Rosie Tool-Cortex v5.3 (`VISION2` Context-Preserving Zoom + 3-Scale Parallax).
 */
#define _POSIX_C_SOURCE 200809L
#include "cu/vision_specialist.h"

#include "core/rosie_base.h"
#include "core/rosie_cu_ground.h"

#include <fcntl.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *const k_v5_sys_stage1 =
    "You are a precise desktop GUI grounding specialist.\n"
    "Locate the exact UI element requested by the user on this screenshot.\n"
    "Reply ONLY with ONE JSON object in 0-1000 normalized coordinates [x1, y1, x2, y2]:\n"
    "{\"box_2d\": [x1, y1, x2, y2]}";

static const char *const k_v5_sys_zoom_ctx =
    "You are Rosie's Context-Preserving 1:1 GUI Microscope.\n"
    "Image 1 is the full desktop with a cyan rectangle marking the zoomed region.\n"
    "Image 2 is the crisp zoomed view of ONLY that cyan rectangle.\n"
    "Locate the exact UI element requested by the user INSIDE Image 2.\n"
    "Reply ONLY with ONE JSON object in 0-1000 normalized coordinates [x1, y1, x2, y2] of Image 2:\n"
    "{\"box_2d\": [x1, y1, x2, y2]}";

static const char *const k_v5_sys_zoom =
    "You are a 1:1 desktop GUI microscope. Locate the requested UI element inside this zoomed crop.\n"
    "Reply ONLY with ONE JSON object in 0-1000 normalized coordinates [x1, y1, x2, y2]:\n"
    "{\"box_2d\": [x1, y1, x2, y2]}";

struct RosieVisionSpecialist {
    char            cli_path[512];
    char            model_path[512];
    char            mmproj_path[512];
    char            model_name[128];
    char            tmp_dir[256];
    bool            available;
    bool            yx_box_order; /* true for Gemma/Gemini [y1,x1,y2,x2]; false for Qwen/Venus/Owl [x1,y1,x2,y2] */

    pid_t           pid;
    FILE           *to_child;
    FILE           *from_child;
    pthread_mutex_t mu;
};

static void update_model_meta(RosieVisionSpecialist *vs) {
    vs->model_name[0] = '\0';
    vs->yx_box_order  = false;
    if (!vs->model_path[0]) return;
    const char *slash = strrchr(vs->model_path, '/');
    const char *base  = slash ? (slash + 1) : vs->model_path;
    rosie_strlcpy(vs->model_name, base, sizeof(vs->model_name));
    char *low = rosie_utf8_tolower(base);
    if (low) {
        vs->yx_box_order = (strstr(low, "gemma") != NULL || strstr(low, "gemini") != NULL);
        free(low);
    }
}

static bool find_pair(const char *dir, const char *model_f, const char *mmproj_f,
                      char *m_out, size_t mcap, char *p_out, size_t pcap) {
    char mp[512], pp[512];
    snprintf(mp, sizeof(mp), "%s/%s", dir, model_f);
    snprintf(pp, sizeof(pp), "%s/%s", dir, mmproj_f);
    if (rosie_fs_exists(mp) && rosie_fs_exists(pp)) {
        rosie_strlcpy(m_out, mp, mcap);
        rosie_strlcpy(p_out, pp, pcap);
        return true;
    }
    return false;
}

static bool find_any_vlm_in_dir(const char *dir, const char *match_substr,
                                char *m_out, size_t mcap, char *p_out, size_t pcap) {
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return false;
    char best_m[512] = "", best_p[512] = "";
    const char *name = NULL;
    while ((name = g_dir_read_name(d)) != NULL) {
        if (!g_str_has_suffix(name, ".gguf") || strstr(name, "mmproj") != NULL) continue;
        if (match_substr && *match_substr && strstr(name, match_substr) == NULL) continue;
        /* Look for matching mmproj in same directory */
        GDir *d2 = g_dir_open(dir, 0, NULL);
        if (!d2) continue;
        const char *n2 = NULL;
        /* Match shared prefix token before first '.' or '-' */
        char stem[48] = "";
        size_t sl = 0u;
        while (name[sl] && name[sl] != '.' && sl + 1u < sizeof(stem)) { stem[sl] = name[sl]; sl++; }
        stem[sl] = '\0';
        char short_stem[24] = "";
        size_t ssl = 0u;
        while (stem[ssl] && stem[ssl] != '-' && ssl + 1u < sizeof(short_stem)) { short_stem[ssl] = stem[ssl]; ssl++; }
        short_stem[ssl] = '\0';

        while ((n2 = g_dir_read_name(d2)) != NULL) {
            if (!g_str_has_suffix(n2, ".gguf") || strstr(n2, "mmproj") == NULL) continue;
            if ((stem[0] && strstr(n2, stem)) || (short_stem[0] && strlen(short_stem) >= 4u && strstr(n2, short_stem))) {
                snprintf(best_m, sizeof(best_m), "%s/%s", dir, name);
                snprintf(best_p, sizeof(best_p), "%s/%s", dir, n2);
                break;
            }
        }
        g_dir_close(d2);
        if (best_m[0]) break;
    }
    g_dir_close(d);
    if (best_m[0] && best_p[0]) {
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

    if (spec && rosie_str_ieq(spec, "off")) return;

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

    /* 2) Env override takes highest priority */
    const char *em = getenv("ROSIE_VISION_MODEL");
    const char *ep = getenv("ROSIE_VISION_MMPROJ");
    if (em && ep && rosie_fs_exists(em) && rosie_fs_exists(ep)) {
        rosie_strlcpy(vs->model_path, em, sizeof(vs->model_path));
        rosie_strlcpy(vs->mmproj_path, ep, sizeof(vs->mmproj_path));
        vs->available = true;
        update_model_meta(vs);
        return;
    }

    char user_dir[512];
    snprintf(user_dir, sizeof(user_dir), "%s/.local/share/rosie/models", home ? home : "");
    const char *dirs[] = { user_dir, "/mnt/cachy_storage/rosie-models" };

    /* 3) Explicit user-selected model substring/name (model-size agnostic!) */
    if (spec && *spec && !rosie_str_ieq(spec, "auto")) {
        for (size_t d = 0; d < ROSIE_ARRAY_LEN(dirs); d++) {
            if (find_any_vlm_in_dir(dirs[d], spec, vs->model_path, sizeof(vs->model_path),
                                    vs->mmproj_path, sizeof(vs->mmproj_path))) {
                vs->available = true;
                update_model_meta(vs);
                return;
            }
        }
    }

    /* 4) Preferred GUI-tuned order, then dynamic fallback to ANY local VLM GGUF+mmproj! */
    static const struct { const char *m; const char *p; } k_models[] = {
        { "UI-Venus-1.5-8B.Q4_K_M.gguf",        "UI-Venus-1.5-8B.mmproj-Q8_0.gguf" },
        { "GUI-Owl-1.5-8B-Instruct.Q4_K_M.gguf","GUI-Owl-1.5-8B-Instruct.mmproj-Q8_0.gguf" },
        { "Qwen3VL-8B-Instruct-Q4_K_M.gguf",    "mmproj-Qwen3VL-8B-Instruct-Q8_0.gguf" },
    };
    for (size_t d = 0; d < ROSIE_ARRAY_LEN(dirs); d++) {
        for (size_t k = 0; k < ROSIE_ARRAY_LEN(k_models); k++) {
            if (find_pair(dirs[d], k_models[k].m, k_models[k].p,
                          vs->model_path, sizeof(vs->model_path),
                          vs->mmproj_path, sizeof(vs->mmproj_path))) {
                vs->available = true;
                update_model_meta(vs);
                return;
            }
        }
        if (find_any_vlm_in_dir(dirs[d], NULL, vs->model_path, sizeof(vs->model_path),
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

static void stop_worker_locked(RosieVisionSpecialist *vs) {
    if (vs->to_child) {
        fprintf(vs->to_child, "QUIT\n");
        fflush(vs->to_child);
        fclose(vs->to_child);
        vs->to_child = NULL;
    }
    if (vs->from_child) {
        fclose(vs->from_child);
        vs->from_child = NULL;
    }
    if (vs->pid > 0) {
        int status = 0;
        waitpid(vs->pid, &status, 0);
        vs->pid = -1;
    }
}

static bool ensure_worker_locked(RosieVisionSpecialist *vs) {
    if (vs->pid > 0 && vs->to_child && vs->from_child) return true;
    if (!vs->available) return false;

    int in_pipe[2], out_pipe[2];
    if (pipe(in_pipe) != 0) return false;
    if (pipe(out_pipe) != 0) { close(in_pipe[0]); close(in_pipe[1]); return false; }

    pid_t pid = fork();
    if (pid < 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        return false;
    }
    if (pid == 0) {
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        execl(vs->cli_path, vs->cli_path,
              "--model", vs->model_path,
              "--mmproj", vs->mmproj_path,
              "--ctx", "8192",
              (char *)NULL);
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);
    vs->pid = pid;
    vs->to_child = fdopen(in_pipe[1], "w");
    vs->from_child = fdopen(out_pipe[0], "r");
    if (!vs->to_child || !vs->from_child) {
        stop_worker_locked(vs);
        return false;
    }

    char line[512] = "";
    if (!fgets(line, sizeof(line), vs->from_child) || strstr(line, "\"ready\":true") == NULL) {
        fprintf(stderr, "rosie-vision: specialist failed to start (%s)\n", line);
        fflush(stderr);
        stop_worker_locked(vs);
        return false;
    }
    fprintf(stderr, "rosie-vision: specialist ready (%s)\n", vs->model_path);
    fflush(stderr);
    return true;
}

static bool write_bin_file(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = (len == 0u || fwrite(data, 1u, len, f) == len);
    fclose(f);
    return ok;
}

static bool parse_worker_text_json(const char *json_line, char *text_out, size_t text_cap) {
    if (!json_line || !text_out || text_cap == 0) return false;
    text_out[0] = '\0';
    g_autoptr(JsonParser) p = json_parser_new();
    if (!json_parser_load_from_data(p, json_line, -1, NULL)) return false;
    JsonNode *root = json_parser_get_root(p);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return false;
    JsonObject *obj = json_node_get_object(root);
    if (!json_object_has_member(obj, "text")) return false;
    const char *t = json_object_get_string_member(obj, "text");
    if (!t) return false;
    rosie_strlcpy(text_out, t, text_cap);
    return true;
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
        return false;
    }
    fprintf(vs->to_child, "VISION %d %d %d %s %s %s\n", w, h, max_tok, p_img, p_sys, p_usr);
    fflush(vs->to_child);

    char line[2048] = "";
    if (!fgets(line, sizeof(line), vs->from_child)) {
        stop_worker_locked(vs);
        return false;
    }
    return parse_worker_text_json(line, text_out, text_cap);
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
        return false;
    }
    fprintf(vs->to_child, "VISION2 %d %d %s %d %d %s %d %s %s\n",
            w1, h1, p_i1, w2, h2, p_i2, max_tok, p_sys, p_usr);
    fflush(vs->to_child);

    char line[2048] = "";
    if (!fgets(line, sizeof(line), vs->from_child)) {
        stop_worker_locked(vs);
        return false;
    }
    return parse_worker_text_json(line, text_out, text_cap);
}

/* Model-agnostic box/point parser supporting:
 *   - Qwen3-VL / UI-Venus-1.5 / GUI-Owl / MAI-UI [x1, y1, x2, y2] in 0..1000
 *   - Gemma / Gemini [y1, x1, y2, x2] in 0..1000 (`yx_order = true`)
 *   - 0.0..1.0 float models (handled inside `rosie_cu_ground_parse_response`)
 *   - Raw pixel-coordinate models (`> 1000`, auto-scaled using `img_w`, `img_h`)
 */
static bool parse_vlm_box(const char *raw, bool yx_order, int32_t img_w, int32_t img_h,
                          float *x1, float *y1, float *x2, float *y2) {
    RosieGroundParsed p;
    if (!rosie_cu_ground_parse_response(raw, &p)) return false;
    if (p.kind == ROSIE_GROUND_BOX2D) {
        if (yx_order) {
            *x1 = p.x1; *y1 = p.y1; *x2 = p.x2; *y2 = p.y2;
        } else {
            *x1 = p.y1; *y1 = p.x1; *x2 = p.y2; *y2 = p.x2;
        }
    } else if (p.kind == ROSIE_GROUND_XY) {
        *x1 = *x2 = p.x;
        *y1 = *y2 = p.y;
    } else {
        return false;
    }
    /* Auto-scale raw pixel outputs (> 1000) back to canonical 0..1000 normalized space */
    if ((*x1 > 1005.0f || *x2 > 1005.0f || *y1 > 1005.0f || *y2 > 1005.0f) && img_w > 0 && img_h > 0) {
        *x1 = (*x1 / (float)img_w) * 1000.0f;
        *x2 = (*x2 / (float)img_w) * 1000.0f;
        *y1 = (*y1 / (float)img_h) * 1000.0f;
        *y2 = (*y2 / (float)img_h) * 1000.0f;
    }
    return true;
}

/* ---------- Public API ---------- */

RosieVisionSpecialist *rosie_vision_specialist_new(void) {
    RosieVisionSpecialist *vs = (RosieVisionSpecialist *)calloc(1u, sizeof(*vs));
    if (!vs) return NULL;
    vs->pid = -1;
    pthread_mutex_init(&vs->mu, NULL);
    const char *rt = g_get_user_runtime_dir();
    snprintf(vs->tmp_dir, sizeof(vs->tmp_dir), "%s/rosie-vspec", rt ? rt : "/tmp");
    g_mkdir_with_parents(vs->tmp_dir, 0700);
    resolve_paths(vs);
    return vs;
}

void rosie_vision_specialist_free(RosieVisionSpecialist *vs) {
    if (!vs) return;
    pthread_mutex_lock(&vs->mu);
    stop_worker_locked(vs);
    pthread_mutex_unlock(&vs->mu);
    pthread_mutex_destroy(&vs->mu);
    free(vs);
}

bool rosie_vision_specialist_available(const RosieVisionSpecialist *vs) {
    return vs && vs->available;
}

const char *rosie_vision_specialist_model_name(const RosieVisionSpecialist *vs) {
    return (vs && vs->model_name[0]) ? vs->model_name : "";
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

bool rosie_vision_specialist_ground(RosieVisionSpecialist *vs,
                                    const uint8_t *rgb, int32_t W, int32_t H,
                                    const char *instruction,
                                    int32_t *x_out, int32_t *y_out,
                                    char *mode_out, size_t mode_cap) {
    if (!vs || !rgb || W <= 0 || H <= 0 || !instruction || !*instruction || !x_out || !y_out) {
        return false;
    }
    if (mode_out && mode_cap > 0) rosie_strlcpy(mode_out, "fail", mode_cap);

    pthread_mutex_lock(&vs->mu);
    if (!ensure_worker_locked(vs)) {
        pthread_mutex_unlock(&vs->mu);
        return false;
    }

    /* Stage 1: Native-aspect-ratio global scout (`max_side <= 1280`, zero distortion!) */
    int32_t max_wh = (W > H) ? W : H;
    float s1_scale = (max_wh > 1280) ? (1280.0f / (float)max_wh) : 1.0f;
    int32_t sw = (int32_t)((float)W * s1_scale + 0.5f);
    int32_t sh = (int32_t)((float)H * s1_scale + 0.5f);
    if (sw < 64) sw = 64;
    if (sh < 64) sh = 64;

    uint8_t *s1_rgb = (uint8_t *)malloc((size_t)sw * (size_t)sh * 3u);
    if (!s1_rgb || !rosie_cu_rgb_resize_bilinear(rgb, W, H, s1_rgb, sw, sh)) {
        free(s1_rgb);
        pthread_mutex_unlock(&vs->mu);
        return false;
    }

    char usr[512], raw1[512] = "";
    snprintf(usr, sizeof(usr), "Locate the UI element to click for: %s", instruction);
    bool ok1 = worker_ask1_locked(vs, s1_rgb, sw, sh, k_v5_sys_stage1, usr, 48, raw1, sizeof(raw1));
    free(s1_rgb);

    float bx1 = 0, by1 = 0, bx2 = 0, by2 = 0;
    if (!ok1 || !parse_vlm_box(raw1, vs->yx_box_order, sw, sh, &bx1, &by1, &bx2, &by2)) {
        fprintf(stderr, "rosie-vision: stage1 parse failed ok=%d raw='%.120s'\n", ok1 ? 1 : 0, raw1);
        fflush(stderr);
        pthread_mutex_unlock(&vs->mu);
        return false;
    }

    float p0x = ((bx1 + bx2) * 0.5f) * (float)W / 1000.0f;
    float p0y = ((by1 + by2) * 0.5f) * (float)H / 1000.0f;
    float bw  = fabsf(bx2 - bx1) * (float)W / 1000.0f;
    float bh  = fabsf(by2 - by1) * (float)H / 1000.0f;

    /* Nyquist 1:1 passthrough on compact screens (<= 1480px) */
    if (max_wh <= 1480) {
        *x_out = (int32_t)(p0x + 0.5f);
        *y_out = (int32_t)(p0y + 0.5f);
        if (mode_out && mode_cap > 0) rosie_strlcpy(mode_out, "v5-s1-1to1", mode_cap);
        pthread_mutex_unlock(&vs->mu);
        return true;
    }

    /* Stage 2: Context-Preserving Multi-Image `VISION2` `[Global + Cyan ROI, Box-Scaled 1:1 Crop]` */
    int32_t min_wh = (W < H) ? W : H;
    int32_t z_side = (max_wh >= 2200) ? 560 : 520;
    int32_t need_side = (int32_t)(fmaxf(bw, bh) * 2.4f);
    if (need_side > z_side) z_side = need_side;
    if (z_side > min_wh) z_side = min_wh;

    RosieCuRect zrect = rosie_cu_ground_clamp_square(W, H, p0x, p0y, z_side);
    int32_t gw = 640;
    int32_t gh = (int32_t)((int64_t)H * 640 / W);
    if (gh < 64) gh = 64;
    if (gh > 640) { gh = 640; gw = (int32_t)((int64_t)W * 640 / H); }

    uint8_t *gmap = (uint8_t *)malloc((size_t)gw * (size_t)gh * 3u);
    uint8_t *zc   = (uint8_t *)malloc((size_t)zrect.w * (size_t)zrect.h * 3u);
    uint8_t *zd   = (uint8_t *)malloc(768u * 768u * 3u);

    float p1x = p0x, p1y = p0y;
    bool has_p1 = false;
    if (gmap && zc && zd &&
        rosie_cu_rgb_resize_bilinear(rgb, W, H, gmap, gw, gh) &&
        rosie_cu_rgb_crop(rgb, W, H, zrect, zc) &&
        rosie_cu_rgb_resize_bilinear(zc, zrect.w, zrect.h, zd, 768, 768)) {
        RosieCuRect groi = {
            (int32_t)((int64_t)zrect.x * gw / W),
            (int32_t)((int64_t)zrect.y * gh / H),
            (int32_t)((int64_t)zrect.w * gw / W),
            (int32_t)((int64_t)zrect.h * gh / H),
        };
        rosie_cu_rgb_draw_roi_frame(gmap, gw, gh, groi, 0u, 240u, 255u, 3);
        (void)rosie_cu_rgb_contrast_lens(zd, 768, 768);

        char u2[512], raw2[512] = "";
        snprintf(u2, sizeof(u2), "Locate the UI element to click INSIDE Image 2 for: %s", instruction);
        if (worker_ask2_locked(vs, gmap, gw, gh, zd, 768, 768, k_v5_sys_zoom_ctx, u2, 48, raw2, sizeof(raw2))) {
            float zx1, zy1, zx2, zy2;
            if (parse_vlm_box(raw2, vs->yx_box_order, 768, 768, &zx1, &zy1, &zx2, &zy2)) {
                p1x = (float)zrect.x + ((zx1 + zx2) * 0.5f) * (float)zrect.w / 1000.0f;
                p1y = (float)zrect.y + ((zy1 + zy2) * 0.5f) * (float)zrect.h / 1000.0f;
                has_p1 = true;
            }
        }
    }
    free(gmap); free(zc); free(zd);

    /* Stage 3: Adaptive Shifted Parallax — skip redundant 3rd VLM pass (~35% faster!) when
     * Stage 1 Global and Stage 2 1:1 Context Zoom already agree within 18 px on a clear target! */
    float p2x = p1x, p2y = p1y;
    bool has_p2 = false;
    float s12_dist = hypotf(p1x - p0x, p1y - p0y);
    bool need_parallax = has_p1 && (s12_dist > 18.0f || fmaxf(bw, bh) < 34.0f);
    if (need_parallax) {
        int32_t p_side = (int32_t)((float)zrect.w * 0.68f);
        if (p_side < 280) p_side = 280;
        if (p_side > min_wh) p_side = min_wh;
        RosieCuRect qrect = rosie_cu_ground_clamp_square(W, H, p1x + 18.0f, p1y - 14.0f, p_side);
        uint8_t *qc = (uint8_t *)malloc((size_t)qrect.w * (size_t)qrect.h * 3u);
        uint8_t *qd = (uint8_t *)malloc(768u * 768u * 3u);
        if (qc && qd && rosie_cu_rgb_crop(rgb, W, H, qrect, qc) &&
            rosie_cu_rgb_resize_bilinear(qc, qrect.w, qrect.h, qd, 768, 768)) {
            (void)rosie_cu_rgb_contrast_lens(qd, 768, 768);
            char raw3[512] = "";
            if (worker_ask1_locked(vs, qd, 768, 768, k_v5_sys_zoom, usr, 48, raw3, sizeof(raw3))) {
                float qx1, qy1, qx2, qy2;
                if (parse_vlm_box(raw3, vs->yx_box_order, 768, 768, &qx1, &qy1, &qx2, &qy2)) {
                    p2x = (float)qrect.x + ((qx1 + qx2) * 0.5f) * (float)qrect.w / 1000.0f;
                    p2y = (float)qrect.y + ((qy1 + qy2) * 0.5f) * (float)qrect.h / 1000.0f;
                    has_p2 = true;
                }
            }
        }
        free(qc); free(qd);
    }

    float fx = p1x, fy = p1y;
    bool sdiv = false;
    if (has_p1) {
        (void)rosie_cu_ground_fuse_3scale(p0x, p0y, true, p1x, p1y, p2x, p2y, has_p2, &fx, &fy, &sdiv);
    } else {
        fx = p0x; fy = p0y;
    }

    *x_out = (int32_t)(fx + 0.5f);
    *y_out = (int32_t)(fy + 0.5f);
    if (mode_out && mode_cap > 0) {
        rosie_strlcpy(mode_out, has_p2 ? "v5-plx" : (has_p1 ? "v5-zoom-fast" : "v5-s1"), mode_cap);
    }
    pthread_mutex_unlock(&vs->mu);
    return true;
}
