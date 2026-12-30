/* Universal Linux Virtual Display Backend (`src/cu/vdisplay_linux.{h,c}`).
 *
 * Implements the pure-C17 `RosieVirtualDisplayBackend` vtable across ALL Linux environments:
 *   1. Hyprland (<=0.56 & 0.57+ HyprLua) : `hyprctl output create headless` + `hl.monitor()` / `keyword monitor`
 *   2. Sway / wlroots                     : `swaymsg create_output` + `output <name> mode <W>x<H>@<HZ>Hz`
 *   3. GNOME Mutter / KDE Plasma 6        : kernel `/sys/class/drm` DPMS probe + XDG ScreenCast `VIRTUAL` (type=4)
 *   4. Linux X11 (XFCE/i3/Cinnamon/MATE)  : `xrandr --query` + CVT-RB `--newmode`/`--addmode`/`--output`
 *
 * Never wakes sleeping physical monitors (`dpms off`), tracks exact ownership so only Rosie-created
 * virtual outputs/modes are removed on disconnect/exit, and cleans up deterministically.
 */
#define _POSIX_C_SOURCE 200809L
#include "cu/vdisplay_linux.h"
#include "cu/capture_portal_pw.h"
#include "core/rosie_base.h"

#include <dirent.h>
#include <glib.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    LVD_COMP_NONE = 0,
    LVD_COMP_HYPRLAND,
    LVD_COMP_SWAY,
    LVD_COMP_PORTAL_VIRTUAL, /* GNOME Mutter / KDE Plasma 6 Wayland (ScreenCast SourceType=VIRTUAL) */
    LVD_COMP_X11             /* X11 XRandR (XFCE, i3, Cinnamon, MATE, KDE/GNOME X11) */
} LVdCompositor;

struct RosieLinuxVDisplay {
    pthread_mutex_t            mu;
    LVdCompositor              comp;
    char                       owned_name[64];
    char                       owned_x11_mode[64];
    bool                       owned_by_rosie;
    bool                       portal_virtual_active;
    int32_t                    cur_w;
    int32_t                    cur_h;
    int32_t                    cur_hz;
    int32_t                    cur_pos_dir; /* 0=auto/headless, +1=extend right, -1=extend left */
    int32_t                    last_phys_w;
    char                       last_awake_phys[64];
    RosieVirtualDisplayBackend vtable;
};

static LVdCompositor detect_compositor(void) {
    if (getenv("HYPRLAND_INSTANCE_SIGNATURE") != NULL) return LVD_COMP_HYPRLAND;
    if (getenv("SWAYSOCK") != NULL)                    return LVD_COMP_SWAY;
    if (getenv("WAYLAND_DISPLAY") != NULL) {
        if (rosie_portal_pw_supports_virtual()) return LVD_COMP_PORTAL_VIRTUAL;
        return LVD_COMP_NONE;
    }
    if (getenv("DISPLAY") != NULL) return LVD_COMP_X11;
    return LVD_COMP_NONE;
}

static char *spawn_capture_stdout(const char *const *argv) {
    char *stdout_buf = NULL;
    gint status = 0;
    GError *err = NULL;
    gboolean ok = g_spawn_sync(
        NULL, (char **)argv, NULL,
        G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, &stdout_buf, NULL, &status, &err
    );
    if (err) g_error_free(err);
    if (!ok || status != 0) {
        g_free(stdout_buf);
        return NULL;
    }
    return stdout_buf;
}

static bool spawn_quiet(const char *const *argv) {
    gint status = 0;
    GError *err = NULL;
    gboolean ok = g_spawn_sync(
        NULL, (char **)argv, NULL,
        G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, NULL, NULL, &status, &err
    );
    if (err) g_error_free(err);
    return ok == TRUE && status == 0;
}

static bool read_small_sysfs(const char *path, char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    size_t n = fread(out, 1u, cap - 1u, fp);
    fclose(fp);
    out[n] = '\0';
    while (n > 0u && (out[n - 1u] == '\n' || out[n - 1u] == '\r' || out[n - 1u] == ' ')) {
        out[--n] = '\0';
    }
    return n > 0u;
}

/* Universal compositor-agnostic Linux kernel DRM connector probe (`/sys/class/drm/card*-*`).
 * Zero root, < 0.2 ms, never wakes sleeping physical monitors! */
static RosieDisplayState probe_linux_drm_sysfs(void) {
    DIR *dir = opendir("/sys/class/drm");
    if (!dir) return ROSIE_DISPLAY_AWAKE;
    RosieDrmConnector conns[32];
    size_t count = 0u;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL && count < 32u) {
        if (strncmp(de->d_name, "card", 4) != 0) continue;
        if (!strchr(de->d_name, '-')) continue; /* skip bare card0/card1 dirs */

        char status_path[320], dpms_path[320], status_val[32], dpms_val[32];
        snprintf(status_path, sizeof(status_path), "/sys/class/drm/%s/status", de->d_name);
        if (!read_small_sysfs(status_path, status_val, sizeof(status_val))) continue;

        RosieDrmConnector *c = &conns[count++];
        memset(c, 0, sizeof(*c));
        rosie_strlcpy(c->name, de->d_name, sizeof(c->name));
        c->connected = (strcmp(status_val, "connected") == 0);

        snprintf(dpms_path, sizeof(dpms_path), "/sys/class/drm/%s/dpms", de->d_name);
        if (read_small_sysfs(dpms_path, dpms_val, sizeof(dpms_val))) {
            c->dpms_on = (strcmp(dpms_val, "On") == 0);
        } else {
            c->dpms_on = c->connected;
        }
    }
    closedir(dir);
    return rosie_vdisplay_classify_drm_connectors(conns, count);
}

static bool probe_x11_dpms_awake(void) {
    /* Check kernel DRM first (instant, zero subprocess); confirm with `xset q` if needed */
    if (probe_linux_drm_sysfs() == ROSIE_DISPLAY_HEADLESS) return false;
    const char *argv[] = { "xset", "q", NULL };
    g_autofree char *out = spawn_capture_stdout(argv);
    if (!out) return true;
    if (strstr(out, "Monitor is Off") || strstr(out, "Monitor is in Standby") ||
        strstr(out, "Monitor is in Suspend")) {
        return false;
    }
    return true;
}

static bool probe_locked(RosieLinuxVDisplay *vd, RosieMonitorProbeResult *res_out,
                         char *x11_cand_out, size_t x11_cand_cap) {
    memset(res_out, 0, sizeof(*res_out));
    res_out->state = ROSIE_DISPLAY_AWAKE;
    if (x11_cand_out && x11_cand_cap > 0u) x11_cand_out[0] = '\0';

    if (vd->comp == LVD_COMP_HYPRLAND) {
        const char *argv[] = { "hyprctl", "-j", "monitors", "all", NULL };
        g_autofree char *json = spawn_capture_stdout(argv);
        if (!json) return false;
        return rosie_vdisplay_parse_hypr_monitors_json(
            json, vd->owned_name[0] ? vd->owned_name : NULL, res_out);
    }
    if (vd->comp == LVD_COMP_SWAY) {
        const char *argv[] = { "swaymsg", "-t", "get_outputs", NULL };
        g_autofree char *json = spawn_capture_stdout(argv);
        if (!json) return false;
        return rosie_vdisplay_parse_sway_outputs_json(
            json, vd->owned_name[0] ? vd->owned_name : NULL, res_out);
    }
    if (vd->comp == LVD_COMP_PORTAL_VIRTUAL) {
        RosieDisplayState st = probe_linux_drm_sysfs();
        if (st == ROSIE_DISPLAY_HEADLESS && vd->portal_virtual_active) {
            st = ROSIE_DISPLAY_VIRTUAL;
        }
        res_out->state = st;
        return true;
    }
    if (vd->comp == LVD_COMP_X11) {
        const char *argv[] = { "xrandr", "--query", NULL };
        g_autofree char *txt = spawn_capture_stdout(argv);
        if (!txt) return false;
        bool dpms_awake = probe_x11_dpms_awake();
        return rosie_vdisplay_parse_xrandr_query(
            txt, vd->owned_name[0] ? vd->owned_name : NULL, dpms_awake,
            res_out, x11_cand_out, x11_cand_cap);
    }
    return false;
}

static RosieDisplayState lvd_probe_state(void *ctx, int32_t *phys_w_out, int32_t *phys_h_out) {
    RosieLinuxVDisplay *vd = (RosieLinuxVDisplay *)ctx;
    if (phys_w_out) *phys_w_out = 0;
    if (phys_h_out) *phys_h_out = 0;
    if (!vd || vd->comp == LVD_COMP_NONE) return ROSIE_DISPLAY_AWAKE;

    pthread_mutex_lock(&vd->mu);
    RosieMonitorProbeResult pr;
    bool ok = probe_locked(vd, &pr, NULL, 0u);
    pthread_mutex_unlock(&vd->mu);

    if (!ok) return ROSIE_DISPLAY_AWAKE;
    if (phys_w_out) *phys_w_out = pr.phys_w;
    if (phys_h_out) *phys_h_out = pr.phys_h;
    return pr.state;
}

static bool output_name_safe(const char *s) {
    if (!s || !*s) return false;
    for (; *s; s++) {
        char c = *s;
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

static bool hyprctl_reply_ok(const char *const *argv) {
    g_autofree char *out = spawn_capture_stdout(argv);
    if (!out) return false;
    return strncmp(out, "ok", 2) == 0;
}

static void cleanup_x11_mode_locked(RosieLinuxVDisplay *vd) {
    if (!vd->owned_by_rosie || !vd->owned_name[0]) return;
    const char *off_argv[] = { "xrandr", "--output", vd->owned_name, "--off", NULL };
    (void)spawn_quiet(off_argv);
    if (vd->owned_x11_mode[0]) {
        const char *del_argv[] = { "xrandr", "--delmode", vd->owned_name, vd->owned_x11_mode, NULL };
        const char *rm_argv[]  = { "xrandr", "--rmmode",  vd->owned_x11_mode, NULL };
        (void)spawn_quiet(del_argv);
        (void)spawn_quiet(rm_argv);
        vd->owned_x11_mode[0] = '\0';
    }
}

static bool apply_x11_mode_locked(RosieLinuxVDisplay *vd,
                                  const char         *out_name,
                                  int32_t             width,
                                  int32_t             height,
                                  int32_t             refresh_hz,
                                  int32_t             pos_dir,
                                  const char         *awake_phys) {
    char mode_name[64], timings[128];
    if (!rosie_vdisplay_build_x11_modeline(width, height, refresh_hz,
                                           mode_name, sizeof(mode_name),
                                           timings, sizeof(timings))) {
        return false;
    }
    /* Split CVT-RB timings into argv tokens cleanly without shell interpolation */
    char *toks[16];
    int ntoks = 0;
    char tcopy[128];
    rosie_strlcpy(tcopy, timings, sizeof(tcopy));
    char *savep = NULL;
    for (char *t = strtok_r(tcopy, " ", &savep); t && ntoks < 14; t = strtok_r(NULL, " ", &savep)) {
        toks[ntoks++] = t;
    }
    if (ntoks < 9) return false;

    const char *new_argv[20];
    int argc = 0;
    new_argv[argc++] = "xrandr";
    new_argv[argc++] = "--newmode";
    new_argv[argc++] = mode_name;
    for (int i = 0; i < ntoks; i++) new_argv[argc++] = toks[i];
    new_argv[argc] = NULL;
    (void)spawn_quiet(new_argv); /* ignore if mode name already registered */

    const char *add_argv[] = { "xrandr", "--addmode", out_name, mode_name, NULL };
    if (!spawn_quiet(add_argv)) return false;

    const char *set_argv[10];
    int sargc = 0;
    set_argv[sargc++] = "xrandr";
    set_argv[sargc++] = "--output";
    set_argv[sargc++] = out_name;
    set_argv[sargc++] = "--mode";
    set_argv[sargc++] = mode_name;
    if (pos_dir != 0 && awake_phys && output_name_safe(awake_phys)) {
        set_argv[sargc++] = (pos_dir > 0) ? "--right-of" : "--left-of";
        set_argv[sargc++] = awake_phys;
    }
    set_argv[sargc] = NULL;
    if (!spawn_quiet(set_argv)) return false;

    /* Remove previous Rosie-created X11 mode if resizing live */
    if (vd->owned_x11_mode[0] && strcmp(vd->owned_x11_mode, mode_name) != 0) {
        const char *del_argv[] = { "xrandr", "--delmode", out_name, vd->owned_x11_mode, NULL };
        const char *rm_argv[]  = { "xrandr", "--rmmode",  vd->owned_x11_mode, NULL };
        (void)spawn_quiet(del_argv);
        (void)spawn_quiet(rm_argv);
    }
    rosie_strlcpy(vd->owned_x11_mode, mode_name, sizeof(vd->owned_x11_mode));
    return true;
}

static bool apply_mode_locked(RosieLinuxVDisplay *vd,
                              const char         *out_name,
                              int32_t             width,
                              int32_t             height,
                              int32_t             refresh_hz,
                              int32_t             pos_dir) {
    if (!output_name_safe(out_name)) return false;
    if (vd->comp == LVD_COMP_HYPRLAND) {
        const char *pos_str = (pos_dir > 0) ? "auto-right" : (pos_dir < 0 ? "auto-left" : "auto");
        char lua_expr[256];
        snprintf(lua_expr, sizeof(lua_expr),
                 "hl.monitor({ output = '%s', mode = '%dx%d@%d', position = '%s', scale = 1 })",
                 out_name, (int)width, (int)height, (int)refresh_hz, pos_str);
        const char *lua_argv[] = { "hyprctl", "eval", lua_expr, NULL };
        bool ok = hyprctl_reply_ok(lua_argv);
        if (!ok) {
            char rule[128];
            snprintf(rule, sizeof(rule), "%s,%dx%d@%d,%s,1",
                     out_name, (int)width, (int)height, (int)refresh_hz, pos_str);
            const char *kw_argv[] = { "hyprctl", "keyword", "monitor", rule, NULL };
            ok = hyprctl_reply_ok(kw_argv);
        }
        if (!ok) return false;
        /* Only steal monitor focus when headless; in 2nd-screen Extend mode keep physical desktop focus intact! */
        if (pos_dir == 0) {
            const char *focus_argv[] = { "hyprctl", "dispatch", "focusmonitor", out_name, NULL };
            (void)spawn_quiet(focus_argv);
        }
        return true;
    }
    if (vd->comp == LVD_COMP_SWAY) {
        char mode[64];
        snprintf(mode, sizeof(mode), "%dx%d@%dHz", (int)width, (int)height, (int)refresh_hz);
        const char *mode_argv[] = { "swaymsg", "output", out_name, "mode", mode, NULL };
        if (!spawn_quiet(mode_argv)) return false;
        if (pos_dir != 0) {
            char xbuf[32];
            int32_t px = (pos_dir > 0) ? (vd->last_phys_w > 0 ? vd->last_phys_w : 1920) : -width;
            snprintf(xbuf, sizeof(xbuf), "%d", (int)px);
            const char *pos_argv[] = { "swaymsg", "output", out_name, "pos", xbuf, "0", NULL };
            (void)spawn_quiet(pos_argv);
        } else {
            const char *focus_argv[] = { "swaymsg", "focus", "output", out_name, NULL };
            (void)spawn_quiet(focus_argv);
        }
        return true;
    }
    if (vd->comp == LVD_COMP_X11) {
        return apply_x11_mode_locked(vd, out_name, width, height, refresh_hz, pos_dir, vd->last_awake_phys);
    }
    return false;
}

static bool lvd_ensure_virtual_at(void                    *ctx,
                                  int32_t                  width,
                                  int32_t                  height,
                                  int32_t                  refresh_hz,
                                  int32_t                  pos_dir,
                                  RosieVirtualDisplayInfo *out) {
    RosieLinuxVDisplay *vd = (RosieLinuxVDisplay *)ctx;
    if (out) memset(out, 0, sizeof(*out));
    if (!vd || vd->comp == LVD_COMP_NONE) return false;

    pthread_mutex_lock(&vd->mu);

    RosieMonitorProbeResult pr;
    char x11_cand[64] = "";
    (void)probe_locked(vd, &pr, x11_cand, sizeof(x11_cand));
    if (pr.phys_w > 0) vd->last_phys_w = pr.phys_w;
    if (pr.awake_physical[0]) rosie_strlcpy(vd->last_awake_phys, pr.awake_physical, sizeof(vd->last_awake_phys));

    if (pos_dir == 0 && pr.state == ROSIE_DISPLAY_AWAKE) {
        pthread_mutex_unlock(&vd->mu);
        return false;
    }

    /* GNOME Mutter / KDE Plasma 6 Wayland: delegate virtual monitor creation directly to
     * XDG ScreenCast Portal (`SourceType = VIRTUAL (4)`) via `portal-virtual:WxH@Hz` target! */
    if (vd->comp == LVD_COMP_PORTAL_VIRTUAL) {
        snprintf(vd->owned_name, sizeof(vd->owned_name), "portal-virtual:%dx%d@%d",
                 (int)width, (int)height, (int)refresh_hz);
        vd->portal_virtual_active = true;
        vd->owned_by_rosie        = true;
        vd->cur_w                 = width;
        vd->cur_h                 = height;
        vd->cur_hz                = refresh_hz;
        vd->cur_pos_dir           = pos_dir;
        if (out) {
            rosie_strlcpy(out->output_name, vd->owned_name, sizeof(out->output_name));
            out->width      = width;
            out->height     = height;
            out->refresh_hz = refresh_hz;
            out->is_virtual = true;
        }
        fprintf(stderr, "rosie-vdisplay: GNOME/KDE Portal virtual display armed (%s, pos=%d)\n",
                vd->owned_name, (int)pos_dir);
        pthread_mutex_unlock(&vd->mu);
        return true;
    }

    /* Linux X11 (XFCE/i3/Cinnamon/MATE): bind CVT-RB virtual mode onto VIRTUAL1/disconnected output */
    if (vd->comp == LVD_COMP_X11) {
        const char *target = vd->owned_name[0] ? vd->owned_name : x11_cand;
        if (!target || !*target ||
            !apply_x11_mode_locked(vd, target, width, height, refresh_hz, pos_dir, vd->last_awake_phys)) {
            pthread_mutex_unlock(&vd->mu);
            return false;
        }
        rosie_strlcpy(vd->owned_name, target, sizeof(vd->owned_name));
        vd->owned_by_rosie = true;
        vd->cur_w          = width;
        vd->cur_h          = height;
        vd->cur_hz         = refresh_hz;
        vd->cur_pos_dir    = pos_dir;
        if (out) {
            rosie_strlcpy(out->output_name, target, sizeof(out->output_name));
            out->width      = width;
            out->height     = height;
            out->refresh_hz = refresh_hz;
            out->is_virtual = true;
        }
        fprintf(stderr, "rosie-vdisplay: active X11 virtual output %s (%dx%d@%dHz, pos=%d)\n",
                target, (int)width, (int)height, (int)refresh_hz, (int)pos_dir);
        pthread_mutex_unlock(&vd->mu);
        return true;
    }

    /* Hyprland / Sway native headless/extend output creation */
    char target[64] = "";
    if (vd->owned_name[0] && (pr.state == ROSIE_DISPLAY_VIRTUAL || pr.existing_headless[0])) {
        rosie_strlcpy(target, vd->owned_name, sizeof(target));
    } else if (pr.existing_headless[0]) {
        rosie_strlcpy(target, pr.existing_headless, sizeof(target));
        rosie_strlcpy(vd->owned_name, target, sizeof(vd->owned_name));
    } else {
        bool created = false;
        if (vd->comp == LVD_COMP_HYPRLAND) {
            const char *create_argv[] = { "hyprctl", "output", "create", "headless", NULL };
            created = spawn_quiet(create_argv);
        } else if (vd->comp == LVD_COMP_SWAY) {
            const char *create_argv[] = { "swaymsg", "create_output", NULL };
            created = spawn_quiet(create_argv);
        }
        if (!created) {
            pthread_mutex_unlock(&vd->mu);
            return false;
        }
        for (int tries = 0; tries < 10; tries++) {
            rosie_sleep_ms(30);
            RosieMonitorProbeResult pr2;
            if (probe_locked(vd, &pr2, NULL, 0u) && pr2.existing_headless[0]) {
                rosie_strlcpy(target, pr2.existing_headless, sizeof(target));
                break;
            }
        }
        if (!target[0]) {
            pthread_mutex_unlock(&vd->mu);
            return false;
        }
        rosie_strlcpy(vd->owned_name, target, sizeof(vd->owned_name));
        vd->owned_by_rosie = true;
    }

    if (!apply_mode_locked(vd, target, width, height, refresh_hz, pos_dir)) {
        pthread_mutex_unlock(&vd->mu);
        return false;
    }
    rosie_sleep_ms(80);

    vd->cur_w       = width;
    vd->cur_h       = height;
    vd->cur_hz      = refresh_hz;
    vd->cur_pos_dir = pos_dir;

    if (out) {
        rosie_strlcpy(out->output_name, target, sizeof(out->output_name));
        out->width      = width;
        out->height     = height;
        out->refresh_hz = refresh_hz;
        out->is_virtual = true;
    }
    fprintf(stderr, "rosie-vdisplay: active virtual output %s (%dx%d@%dHz, pos=%d, owned=%d)\n",
            target, (int)width, (int)height, (int)refresh_hz, (int)pos_dir, vd->owned_by_rosie ? 1 : 0);
    pthread_mutex_unlock(&vd->mu);
    return true;
}

static bool lvd_ensure_virtual(void                    *ctx,
                               int32_t                  width,
                               int32_t                  height,
                               int32_t                  refresh_hz,
                               RosieVirtualDisplayInfo *out) {
    return lvd_ensure_virtual_at(ctx, width, height, refresh_hz, 0, out);
}

static bool lvd_set_mode(void                    *ctx,
                         int32_t                  width,
                         int32_t                  height,
                         int32_t                  refresh_hz,
                         RosieVirtualDisplayInfo *out) {
    RosieLinuxVDisplay *vd = (RosieLinuxVDisplay *)ctx;
    if (out) memset(out, 0, sizeof(*out));
    if (!vd || vd->comp == LVD_COMP_NONE) return false;

    pthread_mutex_lock(&vd->mu);
    if (vd->comp == LVD_COMP_PORTAL_VIRTUAL) {
        snprintf(vd->owned_name, sizeof(vd->owned_name), "portal-virtual:%dx%d@%d",
                 (int)width, (int)height, (int)refresh_hz);
        vd->cur_w  = width;
        vd->cur_h  = height;
        vd->cur_hz = refresh_hz;
        if (out) {
            rosie_strlcpy(out->output_name, vd->owned_name, sizeof(out->output_name));
            out->width      = width;
            out->height     = height;
            out->refresh_hz = refresh_hz;
            out->is_virtual = true;
        }
        pthread_mutex_unlock(&vd->mu);
        return true;
    }
    if (!vd->owned_name[0]) {
        pthread_mutex_unlock(&vd->mu);
        return false;
    }
    bool ok = apply_mode_locked(vd, vd->owned_name, width, height, refresh_hz, vd->cur_pos_dir);
    if (ok) {
        rosie_sleep_ms(60);
        vd->cur_w  = width;
        vd->cur_h  = height;
        vd->cur_hz = refresh_hz;
        if (out) {
            rosie_strlcpy(out->output_name, vd->owned_name, sizeof(out->output_name));
            out->width      = width;
            out->height     = height;
            out->refresh_hz = refresh_hz;
            out->is_virtual = true;
        }
        fprintf(stderr, "rosie-vdisplay: reconfigured %s -> %dx%d@%dHz\n",
                vd->owned_name, (int)width, (int)height, (int)refresh_hz);
    }
    pthread_mutex_unlock(&vd->mu);
    return ok;
}

static void lvd_release_virtual(void *ctx) {
    RosieLinuxVDisplay *vd = (RosieLinuxVDisplay *)ctx;
    if (!vd) return;
    pthread_mutex_lock(&vd->mu);
    if (vd->owned_by_rosie && vd->owned_name[0]) {
        if (vd->comp == LVD_COMP_HYPRLAND) {
            const char *rm_argv[] = { "hyprctl", "output", "remove", vd->owned_name, NULL };
            (void)spawn_quiet(rm_argv);
        } else if (vd->comp == LVD_COMP_SWAY) {
            const char *rm_argv[] = { "swaymsg", "output", vd->owned_name, "unplug", NULL };
            (void)spawn_quiet(rm_argv);
        } else if (vd->comp == LVD_COMP_X11) {
            cleanup_x11_mode_locked(vd);
        }
        fprintf(stderr, "rosie-vdisplay: released virtual output %s\n", vd->owned_name);
    }
    vd->owned_name[0]         = '\0';
    vd->owned_x11_mode[0]     = '\0';
    vd->owned_by_rosie        = false;
    vd->portal_virtual_active = false;
    vd->cur_w                 = 0;
    vd->cur_h                 = 0;
    vd->cur_hz                = 0;
    vd->cur_pos_dir           = 0;
    pthread_mutex_unlock(&vd->mu);
}

RosieLinuxVDisplay *rosie_linux_vdisplay_create(void) {
    RosieLinuxVDisplay *vd = (RosieLinuxVDisplay *)calloc(1u, sizeof(*vd));
    if (!vd) return NULL;
    pthread_mutex_init(&vd->mu, NULL);
    vd->comp = detect_compositor();
    vd->vtable.name              = "linux-vdisplay";
    vd->vtable.probe_state       = lvd_probe_state;
    vd->vtable.ensure_virtual    = lvd_ensure_virtual;
    vd->vtable.ensure_virtual_at = lvd_ensure_virtual_at;
    vd->vtable.set_mode          = lvd_set_mode;
    vd->vtable.release_virtual   = lvd_release_virtual;
    vd->vtable.ctx             = vd;
    return vd;
}

void rosie_linux_vdisplay_destroy(RosieLinuxVDisplay *vd) {
    if (!vd) return;
    lvd_release_virtual(vd);
    pthread_mutex_destroy(&vd->mu);
    free(vd);
}

const RosieVirtualDisplayBackend *rosie_linux_vdisplay_backend(RosieLinuxVDisplay *vd) {
    return vd ? &vd->vtable : NULL;
}
