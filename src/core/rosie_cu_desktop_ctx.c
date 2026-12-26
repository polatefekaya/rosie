/* Pure C17 Portable Desktop Context & Planner Frame Geometry Helpers. */
#include "core/rosie_cu_desktop_ctx.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rosie_cu_planner_frame_dims(int32_t src_w, int32_t src_h, bool sparse_a11y,
                                 int32_t *out_w, int32_t *out_h) {
    if (!out_w || !out_h) return;
    if (src_w <= 0 || src_h <= 0) {
        *out_w = 0;
        *out_h = 0;
        return;
    }
    const int32_t max_edge = sparse_a11y ? 1280 : 1120;
    int32_t vw = src_w;
    int32_t vh = src_h;
    int32_t max_wh = src_w > src_h ? src_w : src_h;
    if (max_wh > max_edge) {
        vw = (int32_t)(((int64_t)src_w * max_edge + max_wh / 2) / max_wh);
        vh = (int32_t)(((int64_t)src_h * max_edge + max_wh / 2) / max_wh);
    }
    if (vw < 64) vw = 64;
    if (vh < 64) vh = 64;
    *out_w = vw;
    *out_h = vh;
}

bool rosie_cu_app_is_browser(const char *app_id) {
    if (!app_id || !*app_id) return false;
    char *cl = rosie_utf8_tolower(app_id);
    if (!cl) return false;
    bool hit = (strstr(cl, "firefox") != NULL || strstr(cl, "zen") != NULL ||
                strstr(cl, "chrom") != NULL || strstr(cl, "brave") != NULL ||
                strstr(cl, "vivaldi") != NULL || strstr(cl, "edge") != NULL ||
                strstr(cl, "librewolf") != NULL || strstr(cl, "opera") != NULL ||
                strstr(cl, "safari") != NULL);
    free(cl);
    return hit;
}

size_t rosie_cu_format_desktop_context(
    const char             *active_app,
    const char             *active_title,
    const char             *open_windows_list,
    const RosieSceneGraph  *browser_scene_opt,
    char                   *out,
    size_t                  out_cap
) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';

    RosieStr s;
    rosie_str_init(&s, 512u);

    const char *app   = (active_app && *active_app) ? active_app : "unknown";
    const char *title = (active_title && *active_title) ? active_title : "";
    rosie_str_append_fmt(&s, "  ACTIVE_APP: %s | ACTIVE_WINDOW_TITLE: %.120s\n", app, title);

    if (open_windows_list && *open_windows_list) {
        rosie_str_append_fmt(&s, "  OPEN_WINDOWS:\n%s", open_windows_list);
        size_t slen = strlen(open_windows_list);
        if (slen > 0u && open_windows_list[slen - 1u] != '\n') {
            rosie_str_append_char(&s, '\n');
        }
    }

    if (browser_scene_opt) {
        if (browser_scene_opt->url[0]) {
            rosie_str_append_fmt(&s, "  ACTIVE_URL: %.140s\n", browser_scene_opt->url);
        }
        if (browser_scene_opt->n_tabs > 0u) {
            rosie_str_append(&s, "  OPEN_TABS: ");
            uint32_t max_t = browser_scene_opt->n_tabs < 8u ? browser_scene_opt->n_tabs : 8u;
            for (uint32_t i = 0u; i < max_t; i++) {
                const RosieSceneTab *tb = &browser_scene_opt->tabs[i];
                if (i > 0u) rosie_str_append(&s, " | ");
                rosie_str_append_fmt(&s, "[%u%s] %.40s",
                                     tb->id, tb->active ? "*" : "",
                                     tb->title[0] ? tb->title : "untitled");
            }
            rosie_str_append_char(&s, '\n');
        }
    }

    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&s);
    return written;
}

void rosie_cu_parse_drag_spec(
    const char *raw_spec,
    char       *mod_out,
    size_t      mod_cap,
    int        *button_out,
    char       *target_out,
    size_t      target_cap
) {
    if (mod_out && mod_cap > 0u) mod_out[0] = '\0';
    if (button_out) *button_out = 1; /* left button default */
    if (target_out && target_cap > 0u) target_out[0] = '\0';
    if (!raw_spec || !*raw_spec) return;

    const char *colon = strchr(raw_spec, ':');
    if (colon && colon > raw_spec && (size_t)(colon - raw_spec) < 24u) {
        char prefix[32];
        size_t plen = (size_t)(colon - raw_spec);
        memcpy(prefix, raw_spec, plen);
        prefix[plen] = '\0';
        char *low = rosie_utf8_tolower(prefix);
        bool recognized = false;
        if (low) {
            if (strstr(low, "middle") || strstr(low, "mid")) {
                if (button_out) *button_out = 2;
                recognized = true;
            } else if (strstr(low, "right")) {
                if (button_out) *button_out = 3;
                recognized = true;
            } else if (strstr(low, "left")) {
                if (button_out) *button_out = 1;
                recognized = true;
            }
            if (strstr(low, "shift")) {
                if (mod_out && mod_cap > 0u) rosie_strlcpy(mod_out, "shift", mod_cap);
                recognized = true;
            } else if (strstr(low, "ctrl") || strstr(low, "control")) {
                if (mod_out && mod_cap > 0u) rosie_strlcpy(mod_out, "ctrl", mod_cap);
                recognized = true;
            } else if (strstr(low, "alt")) {
                if (mod_out && mod_cap > 0u) rosie_strlcpy(mod_out, "alt", mod_cap);
                recognized = true;
            }
            free(low);
        }
        if (recognized) {
            const char *rest = colon + 1;
            while (*rest == ' ' || *rest == '\t') rest++;
            if (target_out && target_cap > 0u) rosie_strlcpy(target_out, rest, target_cap);
            return;
        }
    }

    if (target_out && target_cap > 0u) {
        rosie_strlcpy(target_out, raw_spec, target_cap);
    }
}
