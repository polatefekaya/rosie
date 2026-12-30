/* Universal Linux Compositor Virtual Display Backend implementation. */
#define _POSIX_C_SOURCE 200809L
#include "cu/vdisplay_linux.h"
#include "core/rosie_base.h"

#include <glib.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    LVD_COMP_NONE = 0,
    LVD_COMP_HYPRLAND,
    LVD_COMP_SWAY
} LVdCompositor;

struct RosieLinuxVDisplay {
    pthread_mutex_t            mu;
    LVdCompositor              comp;
    char                       owned_name[64];
    bool                       owned_by_rosie;
    int32_t                    cur_w;
    int32_t                    cur_h;
    int32_t                    cur_hz;
    RosieVirtualDisplayBackend vtable;
};

static LVdCompositor detect_compositor(void) {
    if (getenv("HYPRLAND_INSTANCE_SIGNATURE") != NULL) return LVD_COMP_HYPRLAND;
    if (getenv("SWAYSOCK") != NULL)                    return LVD_COMP_SWAY;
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

static bool probe_locked(RosieLinuxVDisplay *vd, RosieMonitorProbeResult *res_out) {
    memset(res_out, 0, sizeof(*res_out));
    res_out->state = ROSIE_DISPLAY_AWAKE;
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
    return false;
}

static RosieDisplayState lvd_probe_state(void *ctx, int32_t *phys_w_out, int32_t *phys_h_out) {
    RosieLinuxVDisplay *vd = (RosieLinuxVDisplay *)ctx;
    if (phys_w_out) *phys_w_out = 0;
    if (phys_h_out) *phys_h_out = 0;
    if (!vd || vd->comp == LVD_COMP_NONE) return ROSIE_DISPLAY_AWAKE;

    pthread_mutex_lock(&vd->mu);
    RosieMonitorProbeResult pr;
    bool ok = probe_locked(vd, &pr);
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

static bool apply_mode_locked(RosieLinuxVDisplay *vd,
                              const char         *out_name,
                              int32_t             width,
                              int32_t             height,
                              int32_t             refresh_hz) {
    if (!output_name_safe(out_name)) return false;
    if (vd->comp == LVD_COMP_HYPRLAND) {
        /* Hyprland 0.57+ (HyprLua) uses `hyprctl eval "hl.monitor(...)"`;
         * classic Hyprland <= 0.56 uses `hyprctl keyword monitor "..."`.
         * Note: `hyprctl` exits 0 even on "unknown request", so we MUST check stdout == "ok"! */
        char lua_expr[256];
        snprintf(lua_expr, sizeof(lua_expr),
                 "hl.monitor({ output = '%s', mode = '%dx%d@%d', position = 'auto', scale = 1 })",
                 out_name, (int)width, (int)height, (int)refresh_hz);
        const char *lua_argv[] = { "hyprctl", "eval", lua_expr, NULL };
        bool ok = hyprctl_reply_ok(lua_argv);
        if (!ok) {
            char rule[128];
            snprintf(rule, sizeof(rule), "%s,%dx%d@%d,auto,1",
                     out_name, (int)width, (int)height, (int)refresh_hz);
            const char *kw_argv[] = { "hyprctl", "keyword", "monitor", rule, NULL };
            ok = hyprctl_reply_ok(kw_argv);
        }
        if (!ok) return false;

        /* Focus the virtual monitor so clicks, typing, and shortcuts target it immediately
         * without touching physical monitor DPMS! */
        const char *focus_argv[] = { "hyprctl", "dispatch", "focusmonitor", out_name, NULL };
        (void)spawn_quiet(focus_argv);
        return true;
    }
    if (vd->comp == LVD_COMP_SWAY) {
        char mode[64];
        snprintf(mode, sizeof(mode), "%dx%d@%dHz", (int)width, (int)height, (int)refresh_hz);
        const char *mode_argv[] = { "swaymsg", "output", out_name, "mode", mode, NULL };
        if (!spawn_quiet(mode_argv)) return false;
        const char *focus_argv[] = { "swaymsg", "focus", "output", out_name, NULL };
        (void)spawn_quiet(focus_argv);
        return true;
    }
    return false;
}

static bool lvd_ensure_virtual(void                    *ctx,
                               int32_t                  width,
                               int32_t                  height,
                               int32_t                  refresh_hz,
                               RosieVirtualDisplayInfo *out) {
    RosieLinuxVDisplay *vd = (RosieLinuxVDisplay *)ctx;
    if (out) memset(out, 0, sizeof(*out));
    if (!vd || vd->comp == LVD_COMP_NONE) return false;

    pthread_mutex_lock(&vd->mu);

    RosieMonitorProbeResult pr;
    (void)probe_locked(vd, &pr);

    /* If a physical monitor woke up right before creation, never create a redundant virtual output */
    if (pr.state == ROSIE_DISPLAY_AWAKE) {
        pthread_mutex_unlock(&vd->mu);
        return false;
    }

    char target[64] = "";
    if (vd->owned_name[0] && pr.state == ROSIE_DISPLAY_VIRTUAL) {
        rosie_strlcpy(target, vd->owned_name, sizeof(target));
    } else if (pr.existing_headless[0]) {
        /* Reuse an existing HEADLESS-* output rather than piling up duplicates */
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
        /* Wait briefly for compositor to register the new HEADLESS-* output */
        for (int tries = 0; tries < 10; tries++) {
            rosie_sleep_ms(30);
            RosieMonitorProbeResult pr2;
            if (probe_locked(vd, &pr2) && pr2.existing_headless[0]) {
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

    if (!apply_mode_locked(vd, target, width, height, refresh_hz)) {
        pthread_mutex_unlock(&vd->mu);
        return false;
    }
    /* Give Wayland clients ~80ms to receive wl_output + mode events cleanly */
    rosie_sleep_ms(80);

    vd->cur_w  = width;
    vd->cur_h  = height;
    vd->cur_hz = refresh_hz;

    if (out) {
        rosie_strlcpy(out->output_name, target, sizeof(out->output_name));
        out->width      = width;
        out->height     = height;
        out->refresh_hz = refresh_hz;
        out->is_virtual = true;
    }
    fprintf(stderr, "rosie-vdisplay: active headless virtual output %s (%dx%d@%dHz, owned=%d)\n",
            target, (int)width, (int)height, (int)refresh_hz, vd->owned_by_rosie ? 1 : 0);
    pthread_mutex_unlock(&vd->mu);
    return true;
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
    if (!vd->owned_name[0]) {
        pthread_mutex_unlock(&vd->mu);
        return false;
    }
    bool ok = apply_mode_locked(vd, vd->owned_name, width, height, refresh_hz);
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
        }
        fprintf(stderr, "rosie-vdisplay: released virtual output %s\n", vd->owned_name);
    }
    vd->owned_name[0]  = '\0';
    vd->owned_by_rosie = false;
    vd->cur_w          = 0;
    vd->cur_h          = 0;
    vd->cur_hz         = 0;
    pthread_mutex_unlock(&vd->mu);
}

RosieLinuxVDisplay *rosie_linux_vdisplay_create(void) {
    RosieLinuxVDisplay *vd = (RosieLinuxVDisplay *)calloc(1u, sizeof(*vd));
    if (!vd) return NULL;
    pthread_mutex_init(&vd->mu, NULL);
    vd->comp = detect_compositor();
    vd->vtable.name            = "linux-vdisplay";
    vd->vtable.probe_state     = lvd_probe_state;
    vd->vtable.ensure_virtual  = lvd_ensure_virtual;
    vd->vtable.set_mode        = lvd_set_mode;
    vd->vtable.release_virtual = lvd_release_virtual;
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
