/* Pure C17 Portable Virtual / Headless Display Core implementation. */
#include "core/rosie_vdisplay.h"
#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int32_t clamp_even_i32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v & ~1;
}

void rosie_vdisplay_mgr_init(RosieVirtualDisplayManager       *mgr,
                             const RosieVirtualDisplayBackend *backend) {
    if (!mgr) return;
    memset(mgr, 0, sizeof(*mgr));
    mgr->backend = backend;
}

void rosie_vdisplay_mgr_clear(RosieVirtualDisplayManager *mgr) {
    if (!mgr) return;
    if (mgr->virtual_active && mgr->backend && mgr->backend->release_virtual) {
        mgr->backend->release_virtual(mgr->backend->ctx);
    }
    mgr->active_sessions = 0u;
    mgr->virtual_active  = false;
    mgr->active_mode     = ROSIE_DMODE_MIRROR_AUTO;
    memset(&mgr->active_info, 0, sizeof(mgr->active_info));
}

void rosie_vdisplay_select_mode_for_aspect(uint16_t max_dim,
                                           bool     native_res,
                                           uint8_t  target_fps,
                                           int32_t  last_phys_w,
                                           int32_t  last_phys_h,
                                           uint16_t client_w,
                                           uint16_t client_h,
                                           int32_t *w_out,
                                           int32_t *h_out,
                                           int32_t *hz_out) {
    int32_t w = ROSIE_VDISPLAY_DEFAULT_W;
    int32_t h = ROSIE_VDISPLAY_DEFAULT_H;

    /* Match client device aspect ratio cleanly when requested (e.g., 2560x1600 on 16:10 tablet,
     * 2400x1080 on 20:9 phone -> 0 black bars, 0 side cropping!). Guard extreme/malformed ratios. */
    bool valid_client = (client_w >= 320u && client_h >= 240u &&
                         client_w <= 16384u && client_h <= 16384u);
    if (valid_client) {
        double cw = (double)client_w;
        double ch = (double)client_h;
        double ratio = cw / ch;
        /* Clamp pathological ratios (e.g. 1x99999 fuzz) to realistic [0.5 .. 3.6] range */
        if (ratio < 0.5) ratio = 0.5;
        if (ratio > 3.6) ratio = 3.6;

        int32_t target_long = 0;
        if (native_res || max_dim == 0u) {
            int32_t clong = (client_w >= client_h) ? (int32_t)client_w : (int32_t)client_h;
            /* Cap native virtual display to <= 2560 long edge unless user explicitly asks for 4K (3840),
             * or honor exact native up to 3840x2160! */
            target_long = clong;
            if (target_long < 1280) target_long = 1280;
            if (target_long > ROSIE_VDISPLAY_MAX_W) target_long = ROSIE_VDISPLAY_MAX_W;
        } else {
            target_long = (int32_t)max_dim;
            if (target_long < ROSIE_VDISPLAY_MIN_W) target_long = ROSIE_VDISPLAY_MIN_W;
            if (target_long > ROSIE_VDISPLAY_MAX_W) target_long = ROSIE_VDISPLAY_MAX_W;
        }

        if (ratio >= 1.0) {
            w = target_long;
            h = (int32_t)((double)w / ratio + 0.5);
            if (h > ROSIE_VDISPLAY_MAX_H) {
                h = ROSIE_VDISPLAY_MAX_H;
                w = (int32_t)((double)h * ratio + 0.5);
            }
        } else {
            h = target_long;
            if (h > ROSIE_VDISPLAY_MAX_H) h = ROSIE_VDISPLAY_MAX_H;
            w = (int32_t)((double)h * ratio + 0.5);
        }
    } else if (native_res || max_dim == 0u) {
        if (last_phys_w >= ROSIE_VDISPLAY_MIN_W && last_phys_h >= ROSIE_VDISPLAY_MIN_H) {
            w = last_phys_w;
            h = last_phys_h;
        }
    } else if (max_dim >= 3600u) {
        w = 3840; h = 2160;
    } else if (max_dim >= 2400u) {
        w = 2560; h = 1440;
    } else if (max_dim >= 1800u) {
        w = 1920; h = 1080;
    } else if (max_dim >= 1200u) {
        w = 1280; h = 720;
    } else {
        w = (int32_t)max_dim;
        h = (w * 9) / 16;
    }

    int32_t hz = (target_fps > 0u) ? (int32_t)target_fps : ROSIE_VDISPLAY_DEFAULT_HZ;
    if (hz < ROSIE_VDISPLAY_MIN_HZ) hz = ROSIE_VDISPLAY_MIN_HZ;
    if (hz > ROSIE_VDISPLAY_MAX_HZ) hz = ROSIE_VDISPLAY_MAX_HZ;

    w = clamp_even_i32(w, ROSIE_VDISPLAY_MIN_W, ROSIE_VDISPLAY_MAX_W);
    h = clamp_even_i32(h, ROSIE_VDISPLAY_MIN_H, ROSIE_VDISPLAY_MAX_H);

    if (w_out)  *w_out  = w;
    if (h_out)  *h_out  = h;
    if (hz_out) *hz_out = hz;
}

void rosie_vdisplay_select_mode(uint16_t max_dim,
                                bool     native_res,
                                uint8_t  target_fps,
                                int32_t  last_phys_w,
                                int32_t  last_phys_h,
                                int32_t *w_out,
                                int32_t *h_out,
                                int32_t *hz_out) {
    rosie_vdisplay_select_mode_for_aspect(max_dim, native_res, target_fps,
                                          last_phys_w, last_phys_h, 0u, 0u,
                                          w_out, h_out, hz_out);
}

bool rosie_vdisplay_mgr_acquire_mode(RosieVirtualDisplayManager *mgr,
                                     bool                        is_new_session,
                                     uint16_t                    max_dim,
                                     bool                        native_res,
                                     uint8_t                     target_fps,
                                     uint16_t                    client_w,
                                     uint16_t                    client_h,
                                     RosieDisplayMode            mode,
                                     RosieVirtualDisplayInfo    *info_out) {
    if (info_out) memset(info_out, 0, sizeof(*info_out));
    if (!mgr || !mgr->backend) return false;
    if (is_new_session) mgr->active_sessions++;
    if (mode != ROSIE_DMODE_EXTEND_RIGHT && mode != ROSIE_DMODE_EXTEND_LEFT) {
        mode = ROSIE_DMODE_MIRROR_AUTO;
    }

    int32_t phys_w = 0, phys_h = 0;
    RosieDisplayState st = mgr->backend->probe_state
        ? mgr->backend->probe_state(mgr->backend->ctx, &phys_w, &phys_h)
        : ROSIE_DISPLAY_AWAKE;

    if (phys_w >= ROSIE_VDISPLAY_MIN_W && phys_h >= ROSIE_VDISPLAY_MIN_H) {
        mgr->last_phys_w = phys_w;
        mgr->last_phys_h = phys_h;
    }

    bool extend = (mode == ROSIE_DMODE_EXTEND_RIGHT || mode == ROSIE_DMODE_EXTEND_LEFT);

    /* In Mirror/Auto mode, if a physical monitor is awake (or woke up), release any virtual
     * display so the user gets their real physical desktop back seamlessly! */
    if (!extend && st == ROSIE_DISPLAY_AWAKE) {
        if (mgr->virtual_active && mgr->backend->release_virtual) {
            mgr->backend->release_virtual(mgr->backend->ctx);
            mgr->virtual_active = false;
            mgr->active_mode    = ROSIE_DMODE_MIRROR_AUTO;
            memset(&mgr->active_info, 0, sizeof(mgr->active_info));
        }
        return false;
    }

    int32_t req_w = 0, req_h = 0, req_hz = 0;
    rosie_vdisplay_select_mode_for_aspect(max_dim, native_res, target_fps,
                                          mgr->last_phys_w, mgr->last_phys_h,
                                          client_w, client_h,
                                          &req_w, &req_h, &req_hz);

    bool mode_unchanged = (mgr->active_mode == mode);
    bool already_virt   = mgr->virtual_active && (extend || st == ROSIE_DISPLAY_VIRTUAL);
    if (already_virt && mode_unchanged) {
        if (mgr->active_info.width == req_w &&
            mgr->active_info.height == req_h &&
            mgr->active_info.refresh_hz == req_hz) {
            if (info_out) *info_out = mgr->active_info;
            return true;
        }
        if (mgr->backend->set_mode) {
            RosieVirtualDisplayInfo updated;
            memset(&updated, 0, sizeof(updated));
            if (mgr->backend->set_mode(mgr->backend->ctx, req_w, req_h, req_hz, &updated)) {
                mgr->active_info = updated;
                if (info_out) *info_out = updated;
                return true;
            }
        }
    }

    int32_t pos_dir = (mode == ROSIE_DMODE_EXTEND_RIGHT) ? 1 :
                      (mode == ROSIE_DMODE_EXTEND_LEFT)  ? -1 : 0;
    RosieVirtualDisplayInfo created;
    memset(&created, 0, sizeof(created));
    bool ok = false;
    if (mgr->backend->ensure_virtual_at) {
        ok = mgr->backend->ensure_virtual_at(mgr->backend->ctx, req_w, req_h, req_hz, pos_dir, &created);
    } else if (mgr->backend->ensure_virtual) {
        ok = mgr->backend->ensure_virtual(mgr->backend->ctx, req_w, req_h, req_hz, &created);
    }
    if (!ok) return false;

    mgr->virtual_active = true;
    mgr->active_mode    = mode;
    mgr->active_info    = created;
    if (info_out) *info_out = created;
    return true;
}

bool rosie_vdisplay_mgr_acquire_ex(RosieVirtualDisplayManager *mgr,
                                   bool                        is_new_session,
                                   uint16_t                    max_dim,
                                   bool                        native_res,
                                   uint8_t                     target_fps,
                                   uint16_t                    client_w,
                                   uint16_t                    client_h,
                                   RosieVirtualDisplayInfo    *info_out) {
    return rosie_vdisplay_mgr_acquire_mode(mgr, is_new_session, max_dim, native_res, target_fps,
                                           client_w, client_h, ROSIE_DMODE_MIRROR_AUTO, info_out);
}

bool rosie_vdisplay_mgr_acquire(RosieVirtualDisplayManager *mgr,
                                bool                        is_new_session,
                                uint16_t                    max_dim,
                                bool                        native_res,
                                uint8_t                     target_fps,
                                RosieVirtualDisplayInfo    *info_out) {
    return rosie_vdisplay_mgr_acquire_ex(mgr, is_new_session, max_dim, native_res, target_fps,
                                         0u, 0u, info_out);
}

void rosie_vdisplay_mgr_release(RosieVirtualDisplayManager *mgr) {
    if (!mgr) return;
    if (mgr->active_sessions > 0u) mgr->active_sessions--;
    if (mgr->active_sessions == 0u && mgr->virtual_active) {
        if (mgr->backend && mgr->backend->release_virtual) {
            mgr->backend->release_virtual(mgr->backend->ctx);
        }
        mgr->virtual_active = false;
        mgr->active_mode    = ROSIE_DMODE_MIRROR_AUTO;
        memset(&mgr->active_info, 0, sizeof(mgr->active_info));
    }
}

const char *rosie_vdisplay_mgr_active_output(const RosieVirtualDisplayManager *mgr) {
    if (!mgr || !mgr->virtual_active || !mgr->active_info.output_name[0]) return NULL;
    return mgr->active_info.output_name;
}

/* ---------------- Minimal Zero-Dependency JSON Object Scanner ---------------- */

/* Find next top-level `{ ... }` object inside a JSON array `[ {...}, {...} ]`. */
static const char *next_top_object(const char *p, const char **end_out) {
    if (!p || !end_out) return NULL;
    bool in_str = false;
    bool esc = false;
    while (*p) {
        char c = *p;
        if (in_str) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') in_str = false;
        } else {
            if (c == '"') in_str = true;
            else if (c == '{') {
                const char *start = p++;
                int depth = 1;
                while (*p && depth > 0) {
                    char k = *p++;
                    if (in_str) {
                        if (esc) esc = false;
                        else if (k == '\\') esc = true;
                        else if (k == '"') in_str = false;
                    } else {
                        if (k == '"') in_str = true;
                        else if (k == '{') depth++;
                        else if (k == '}') depth--;
                    }
                }
                if (depth == 0) {
                    *end_out = p;
                    return start;
                }
                return NULL;
            }
        }
        p++;
    }
    return NULL;
}

/* Locate `"key" :` within `[obj, obj_end)` at nesting depth <= max_depth (1 = top level of object). */
static const char *find_json_value(const char *obj, const char *obj_end,
                                   const char *key, int max_depth) {
    size_t klen = strlen(key);
    int depth = 0;
    bool in_str = false;
    bool esc = false;
    for (const char *p = obj; p < obj_end; p++) {
        char c = *p;
        if (in_str) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') in_str = false;
            continue;
        }
        if (c == '{') { depth++; continue; }
        if (c == '}') { depth--; continue; }
        if (c == '"' && depth >= 1 && depth <= max_depth) {
            const char *ks = p + 1;
            const char *q = ks;
            while (q < obj_end && *q != '"') {
                if (*q == '\\' && q + 1 < obj_end) q++;
                q++;
            }
            if (q < obj_end && (size_t)(q - ks) == klen && memcmp(ks, key, klen) == 0) {
                const char *after = q + 1;
                while (after < obj_end && isspace((unsigned char)*after)) after++;
                if (after < obj_end && *after == ':') {
                    after++;
                    while (after < obj_end && isspace((unsigned char)*after)) after++;
                    return after;
                }
            }
            p = q;
        }
    }
    return NULL;
}

static bool extract_json_str(const char *obj, const char *obj_end,
                             const char *key, int max_depth,
                             char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const char *v = find_json_value(obj, obj_end, key, max_depth);
    if (!v || v >= obj_end || *v != '"') return false;
    v++;
    size_t pos = 0u;
    while (v < obj_end && *v != '"') {
        if (*v == '\\' && v + 1 < obj_end) v++;
        if (pos + 1u < cap) out[pos++] = *v;
        v++;
    }
    out[pos] = '\0';
    return true;
}

static bool extract_json_bool(const char *obj, const char *obj_end,
                              const char *key, int max_depth, bool *out) {
    const char *v = find_json_value(obj, obj_end, key, max_depth);
    if (!v || v >= obj_end) return false;
    if ((size_t)(obj_end - v) >= 4u && memcmp(v, "true", 4u) == 0) { *out = true; return true; }
    if ((size_t)(obj_end - v) >= 5u && memcmp(v, "false", 5u) == 0) { *out = false; return true; }
    if (*v == '1') { *out = true; return true; }
    if (*v == '0') { *out = false; return true; }
    return false;
}

static bool extract_json_i32(const char *obj, const char *obj_end,
                             const char *key, int max_depth, int32_t *out) {
    const char *v = find_json_value(obj, obj_end, key, max_depth);
    if (!v || v >= obj_end) return false;
    if (*v != '-' && !isdigit((unsigned char)*v)) return false;
    char *endp = NULL;
    long val = strtol(v, &endp, 10);
    if (!endp || endp == v) return false;
    *out = (int32_t)val;
    return true;
}

static bool is_headless_name(const char *name) {
    if (!name || !*name) return true;
    return strcmp(name, "FALLBACK") == 0 ||
           strncmp(name, "FALLBACK-", 9) == 0 ||
           strncmp(name, "HEADLESS-", 9) == 0 ||
           strncmp(name, "headless-", 9) == 0 ||
           strncmp(name, "rosie-virt", 10) == 0;
}

bool rosie_vdisplay_parse_hypr_monitors_json(const char              *json,
                                             const char              *owned_virtual_name,
                                             RosieMonitorProbeResult *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->state = ROSIE_DISPLAY_AWAKE;
    if (!json || !*json) return false;

    const char *p = json;
    const char *end = NULL;
    int total_objs = 0;
    bool has_awake_physical = false;
    bool has_owned_virtual  = false;

    while ((p = next_top_object(p, &end)) != NULL) {
        total_objs++;
        char name[64] = "";
        char backend[32] = "";
        bool dpms = true;
        bool disabled = false;
        int32_t w = 0, h = 0;

        (void)extract_json_str(p, end, "name", 1, name, sizeof(name));
        (void)extract_json_str(p, end, "backend", 2, backend, sizeof(backend));
        (void)extract_json_bool(p, end, "dpmsStatus", 1, &dpms);
        (void)extract_json_bool(p, end, "disabled", 1, &disabled);
        (void)extract_json_i32(p, end, "width", 1, &w);
        (void)extract_json_i32(p, end, "height", 1, &h);

        bool is_fb = (strcmp(name, "FALLBACK") == 0 || strncmp(name, "FALLBACK-", 9) == 0);
        bool is_virt = is_headless_name(name) || strcmp(backend, "headless") == 0;

        if (is_fb) out->has_fallback = true;
        if (owned_virtual_name && *owned_virtual_name && strcmp(name, owned_virtual_name) == 0 && !disabled) {
            has_owned_virtual = true;
        }
        if (!is_fb && is_virt && !disabled && !out->existing_headless[0]) {
            rosie_strlcpy(out->existing_headless, name, sizeof(out->existing_headless));
        }
        if (!is_virt) {
            if (w >= ROSIE_VDISPLAY_MIN_W && h >= ROSIE_VDISPLAY_MIN_H && out->phys_w == 0) {
                out->phys_w = w;
                out->phys_h = h;
            }
            if (dpms && !disabled) {
                has_awake_physical = true;
                if (!out->awake_physical[0]) {
                    rosie_strlcpy(out->awake_physical, name, sizeof(out->awake_physical));
                }
            }
        }
        p = end;
    }

    if (total_objs == 0) return false;
    if (has_awake_physical) {
        out->state = ROSIE_DISPLAY_AWAKE;
    } else if (has_owned_virtual) {
        out->state = ROSIE_DISPLAY_VIRTUAL;
    } else {
        out->state = ROSIE_DISPLAY_HEADLESS;
    }
    return true;
}

bool rosie_vdisplay_parse_sway_outputs_json(const char              *json,
                                            const char              *owned_virtual_name,
                                            RosieMonitorProbeResult *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->state = ROSIE_DISPLAY_AWAKE;
    if (!json || !*json) return false;

    const char *p = json;
    const char *end = NULL;
    int total_objs = 0;
    bool has_awake_physical = false;
    bool has_owned_virtual  = false;

    while ((p = next_top_object(p, &end)) != NULL) {
        total_objs++;
        char name[64] = "";
        bool active = false;
        bool dpms = true;
        int32_t w = 0, h = 0;

        (void)extract_json_str(p, end, "name", 1, name, sizeof(name));
        (void)extract_json_bool(p, end, "active", 1, &active);
        (void)extract_json_bool(p, end, "dpms", 1, &dpms);
        (void)extract_json_i32(p, end, "width", 2, &w);
        (void)extract_json_i32(p, end, "height", 2, &h);

        bool is_virt = is_headless_name(name);
        if (owned_virtual_name && *owned_virtual_name && strcmp(name, owned_virtual_name) == 0 && active) {
            has_owned_virtual = true;
        }
        if (is_virt && active && !out->existing_headless[0]) {
            rosie_strlcpy(out->existing_headless, name, sizeof(out->existing_headless));
        }
        if (!is_virt) {
            if (w >= ROSIE_VDISPLAY_MIN_W && h >= ROSIE_VDISPLAY_MIN_H && out->phys_w == 0) {
                out->phys_w = w;
                out->phys_h = h;
            }
            if (active && dpms) {
                has_awake_physical = true;
                if (!out->awake_physical[0]) {
                    rosie_strlcpy(out->awake_physical, name, sizeof(out->awake_physical));
                }
            }
        }
        p = end;
    }

    if (total_objs == 0) return false;
    if (has_awake_physical) {
        out->state = ROSIE_DISPLAY_AWAKE;
    } else if (has_owned_virtual) {
        out->state = ROSIE_DISPLAY_VIRTUAL;
    } else {
        out->state = ROSIE_DISPLAY_HEADLESS;
    }
    return true;
}

static bool ascii_contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0u;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

RosieDisplayState rosie_vdisplay_classify_drm_connectors(const RosieDrmConnector *conns,
                                                         size_t                   count) {
    if (!conns || count == 0u) return ROSIE_DISPLAY_AWAKE;
    bool has_physical_awake = false;
    bool has_virtual_active = false;
    for (size_t i = 0u; i < count; i++) {
        bool virt = conns[i].is_virtual ||
                    ascii_contains_ci(conns[i].name, "Writeback") ||
                    ascii_contains_ci(conns[i].name, "Virtual") ||
                    ascii_contains_ci(conns[i].name, "VKMS");
        if (virt) {
            if (conns[i].connected && conns[i].dpms_on) has_virtual_active = true;
            continue;
        }
        if (conns[i].connected && conns[i].dpms_on) {
            has_physical_awake = true;
        }
    }
    if (has_physical_awake) return ROSIE_DISPLAY_AWAKE;
    if (has_virtual_active) return ROSIE_DISPLAY_VIRTUAL;
    return ROSIE_DISPLAY_HEADLESS;
}

bool rosie_vdisplay_parse_xrandr_query(const char              *xrandr_text,
                                       const char              *owned_virtual_name,
                                       bool                     dpms_awake,
                                       RosieMonitorProbeResult *out,
                                       char                    *virtual_candidate_out,
                                       size_t                   candidate_cap) {
    if (virtual_candidate_out && candidate_cap > 0u) virtual_candidate_out[0] = '\0';
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->state = ROSIE_DISPLAY_AWAKE;
    if (!xrandr_text || !*xrandr_text) return false;

    bool has_awake_physical = false;
    bool has_owned_virtual  = false;
    bool saw_any_output     = false;
    char fallback_disc[64]  = "";
    char virt_cand[64]      = "";

    const char *p = xrandr_text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);

        if (len > 0u && !isspace((unsigned char)p[0]) && strncmp(p, "Screen ", 7) != 0) {
            char line[256];
            size_t cp = len < sizeof(line) - 1u ? len : sizeof(line) - 1u;
            memcpy(line, p, cp);
            line[cp] = '\0';

            char name[64] = "";
            size_t ni = 0u;
            while (ni < cp && !isspace((unsigned char)line[ni]) && ni + 1u < sizeof(name)) {
                name[ni] = line[ni];
                ni++;
            }
            name[ni] = '\0';

            const char *rest = line + ni;
            while (*rest && isspace((unsigned char)*rest)) rest++;

            bool is_conn = (strncmp(rest, "connected", 9) == 0);
            bool is_disc = (strncmp(rest, "disconnected", 12) == 0);
            if (is_conn || is_disc) {
                saw_any_output = true;
                bool is_virt_out = (strncmp(name, "VIRTUAL", 7) == 0) ||
                                   (strncmp(name, "Virtual", 7) == 0) ||
                                   (strncmp(name, "HEADLESS", 8) == 0) ||
                                   (strncmp(name, "DVI-I-1-1", 9) == 0);

                int32_t mw = 0, mh = 0;
                bool has_active_mode = false;
                for (const char *q = rest; *q; q++) {
                    if (isdigit((unsigned char)*q)) {
                        char *e1 = NULL, *e2 = NULL;
                        long wv = strtol(q, &e1, 10);
                        if (e1 && *e1 == 'x' && isdigit((unsigned char)e1[1])) {
                            long hv = strtol(e1 + 1, &e2, 10);
                            if (e2 && (*e2 == '+' || *e2 == '-') &&
                                wv >= ROSIE_VDISPLAY_MIN_W && hv >= ROSIE_VDISPLAY_MIN_H) {
                                mw = (int32_t)wv;
                                mh = (int32_t)hv;
                                has_active_mode = true;
                                break;
                            }
                        }
                    }
                }

                if (owned_virtual_name && *owned_virtual_name &&
                    strcmp(name, owned_virtual_name) == 0 && has_active_mode) {
                    has_owned_virtual = true;
                }
                if (is_virt_out && !virt_cand[0]) {
                    rosie_strlcpy(virt_cand, name, sizeof(virt_cand));
                }
                if (is_disc && !is_virt_out && !fallback_disc[0]) {
                    rosie_strlcpy(fallback_disc, name, sizeof(fallback_disc));
                }
                if (!is_virt_out && is_conn) {
                    if (has_active_mode && out->phys_w == 0) {
                        out->phys_w = mw;
                        out->phys_h = mh;
                    }
                    if (has_active_mode && dpms_awake) {
                        has_awake_physical = true;
                        if (!out->awake_physical[0]) {
                            rosie_strlcpy(out->awake_physical, name, sizeof(out->awake_physical));
                        }
                    }
                }
                if (is_virt_out && has_active_mode && !out->existing_headless[0]) {
                    rosie_strlcpy(out->existing_headless, name, sizeof(out->existing_headless));
                }
            }
        }
        p = eol ? (eol + 1) : (p + len);
    }

    if (!saw_any_output) return false;
    if (virtual_candidate_out && candidate_cap > 0u) {
        const char *pick = virt_cand[0] ? virt_cand : fallback_disc;
        rosie_strlcpy(virtual_candidate_out, pick, candidate_cap);
    }
    if (has_awake_physical) {
        out->state = ROSIE_DISPLAY_AWAKE;
    } else if (has_owned_virtual) {
        out->state = ROSIE_DISPLAY_VIRTUAL;
    } else {
        out->state = ROSIE_DISPLAY_HEADLESS;
    }
    return true;
}

bool rosie_vdisplay_build_x11_modeline(int32_t width,
                                       int32_t height,
                                       int32_t refresh_hz,
                                       char   *mode_name_out,
                                       size_t  mode_name_cap,
                                       char   *timings_out,
                                       size_t  timings_cap) {
    if (!mode_name_out || mode_name_cap < 16u || !timings_out || timings_cap < 48u) return false;
    if (width < ROSIE_VDISPLAY_MIN_W || width > ROSIE_VDISPLAY_MAX_W ||
        height < ROSIE_VDISPLAY_MIN_H || height > ROSIE_VDISPLAY_MAX_H ||
        refresh_hz < ROSIE_VDISPLAY_MIN_HZ || refresh_hz > ROSIE_VDISPLAY_MAX_HZ) {
        return false;
    }
    int32_t w = width & ~7;
    int32_t h = height & ~1;
    int32_t h_sync_start = w + 48;
    int32_t h_sync_end   = h_sync_start + 32;
    int32_t h_total      = w + 160;
    int32_t v_sync_start = h + 3;
    int32_t v_sync_end   = v_sync_start + 5;
    int32_t v_total      = h + 32;
    double  pclk_mhz     = ((double)h_total * (double)v_total * (double)refresh_hz) / 1000000.0;

    snprintf(mode_name_out, mode_name_cap, "rosie_%dx%d_%d", (int)w, (int)h, (int)refresh_hz);
    snprintf(timings_out, timings_cap, "%.2f %d %d %d %d %d %d %d %d +hsync -vsync",
             pclk_mhz, (int)w, (int)h_sync_start, (int)h_sync_end, (int)h_total,
             (int)h, (int)v_sync_start, (int)v_sync_end, (int)v_total);
    return true;
}

bool rosie_vdisplay_is_win_virtual_adapter(const char *adapter_desc) {
    if (!adapter_desc || !*adapter_desc) return false;
    static const char *const k_patterns[] = {
        "Virtual Display",
        "Indirect Display",
        "IddSampleDriver",
        "SudoVDA",
        "SudoMaker",
        "Parsec Virtual",
        "MttVDD",
        "MikeTheTech",
        "Amyuni",
        "LuminonCore",
        "Rosie Virtual",
        "Spacedesk",
    };
    for (size_t i = 0u; i < sizeof(k_patterns) / sizeof(k_patterns[0]); i++) {
        if (ascii_contains_ci(adapter_desc, k_patterns[i])) return true;
    }
    return false;
}
