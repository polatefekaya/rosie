/* Pure C17 Platform-Agnostic Visual Grounding & Iterative 1:1 Square Zoom Engine. */
#include "core/rosie_cu_ground.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_sys_stage1 =
    "You are Rosie's Stage-1 OS UI Grounder. You see a full desktop screenshot and a ranked list of "
    "OCR text labels detected on screen ([id] \"text\" @ (x,y) in 0-1000).\n"
    "Reply ONLY with ONE JSON object following these strict rules:\n"
    "1. {\"som\": <id>} - ONLY when OCR text element [id] ITSELF is the exact clickable button, menu item, tab, or link.\n"
    "2. {\"anchor\": <id>, \"dir\": \"left|right|above|below|near\"} - when the target is a small icon, arrow, '+', 'X', "
    "checkbox, collapse chevron, or input box NEXT TO / ABOVE / BELOW OCR label [id].\n"
    "3. {\"box_2d\": [ymin, xmin, ymax, xmax]} - when the target is a standalone visual icon, toolbar button, slider, "
    "or element with no matching OCR label (0-1000 normalized coordinates).";

static const char *const k_sys_zoom =
    "You are Rosie's High-Resolution 1:1 Zoom Grounder. You are looking at a crisp zoomed crop of the desktop.\n"
    "Locate the EXACT UI element to click for the instruction and reply ONLY with JSON:\n"
    "{\"box_2d\": [ymin, xmin, ymax, xmax]} in 0-1000 coordinates of THIS zoomed crop.";

bool rosie_cu_rgb_resize_bilinear(const uint8_t *src_rgb, int32_t sw, int32_t sh,
                                  uint8_t *dst_rgb, int32_t dw, int32_t dh) {
    if (!src_rgb || !dst_rgb || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return false;
    const float sx = (dw > 1) ? ((float)(sw - 1) / (float)(dw - 1)) : 0.0f;
    const float sy = (dh > 1) ? ((float)(sh - 1) / (float)(dh - 1)) : 0.0f;

    for (int32_t y = 0; y < dh; y++) {
        float fy = (float)y * sy;
        int32_t y0 = (int32_t)fy;
        int32_t y1 = (y0 + 1 < sh) ? (y0 + 1) : (sh - 1);
        float wy = fy - (float)y0;
        float iwy = 1.0f - wy;
        const uint8_t *row0 = src_rgb + (size_t)y0 * (size_t)sw * 3u;
        const uint8_t *row1 = src_rgb + (size_t)y1 * (size_t)sw * 3u;
        uint8_t *out = dst_rgb + (size_t)y * (size_t)dw * 3u;

        for (int32_t x = 0; x < dw; x++) {
            float fx = (float)x * sx;
            int32_t x0 = (int32_t)fx;
            int32_t x1 = (x0 + 1 < sw) ? (x0 + 1) : (sw - 1);
            float wx = fx - (float)x0;
            float iwx = 1.0f - wx;

            const uint8_t *p00 = row0 + (size_t)x0 * 3u;
            const uint8_t *p10 = row0 + (size_t)x1 * 3u;
            const uint8_t *p01 = row1 + (size_t)x0 * 3u;
            const uint8_t *p11 = row1 + (size_t)x1 * 3u;

            for (int c = 0; c < 3; c++) {
                float top = (float)p00[c] * iwx + (float)p10[c] * wx;
                float bot = (float)p01[c] * iwx + (float)p11[c] * wx;
                float v   = top * iwy + bot * wy + 0.5f;
                int iv = (int)v;
                if (iv < 0) iv = 0;
                if (iv > 255) iv = 255;
                out[x * 3 + c] = (uint8_t)iv;
            }
        }
    }
    return true;
}

bool rosie_cu_rgb_crop(const uint8_t *src_rgb, int32_t sw, int32_t sh,
                       RosieCuRect rect, uint8_t *dst_rgb) {
    if (!src_rgb || !dst_rgb || sw <= 0 || sh <= 0) return false;
    if (rect.x < 0 || rect.y < 0 || rect.w <= 0 || rect.h <= 0) return false;
    if (rect.x + rect.w > sw || rect.y + rect.h > sh) return false;

    const size_t row_bytes = (size_t)rect.w * 3u;
    for (int32_t y = 0; y < rect.h; y++) {
        const uint8_t *src = src_rgb + ((size_t)(rect.y + y) * (size_t)sw + (size_t)rect.x) * 3u;
        uint8_t *dst = dst_rgb + (size_t)y * row_bytes;
        memcpy(dst, src, row_bytes);
    }
    return true;
}

RosieCuRect rosie_cu_ground_clamp_square(int32_t W, int32_t H, float cx, float cy, int32_t side) {
    int32_t s = side;
    if (s < 256) s = 256;
    if (s > W) s = W;
    if (s > H) s = H;
    int32_t x = (int32_t)floorf(cx - (float)s * 0.5f);
    int32_t y = (int32_t)floorf(cy - (float)s * 0.5f);
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > W - s) x = W - s;
    if (y > H - s) y = H - s;
    return (RosieCuRect){ x, y, s, s };
}

static void to_lower_copy(const char *src, char *dst, size_t cap) {
    size_t i = 0;
    while (src && src[i] && i + 1u < cap) {
        dst[i] = (char)tolower((unsigned char)src[i]);
        i++;
    }
    dst[i] = '\0';
}

static bool contains_word(const char *haystack, const char *word) {
    size_t wlen = strlen(word);
    if (wlen == 0u) return false;
    const char *p = haystack;
    while ((p = strstr(p, word)) != NULL) {
        bool left_ok = (p == haystack) || !isalnum((unsigned char)p[-1]);
        bool right_ok = !isalnum((unsigned char)p[wlen]);
        if (left_ok && right_ok) return true;
        p += wlen;
    }
    return false;
}

static bool is_stopword(const char *w) {
    static const char *const k_stop[] = {
        "the", "for", "and", "want", "to", "in", "of", "on", "at", "click", "open",
        "select", "button", "icon", "this", "that", "with", "from", "into", "screen",
        "window", "application", "area", "find", "look", "press", "tap", "using"
    };
    for (size_t i = 0; i < sizeof(k_stop) / sizeof(k_stop[0]); i++) {
        if (strcmp(w, k_stop[i]) == 0) return true;
    }
    return false;
}

size_t rosie_cu_ground_rank_scene(const RosieSceneGraph *scene, const char *instruction,
                                  uint32_t *node_indices_out, size_t max_out) {
    if (!scene || !instruction || !node_indices_out || max_out == 0u || scene->n_nodes == 0u) return 0u;

    char instr_lo[512];
    to_lower_copy(instruction, instr_lo, sizeof(instr_lo));

    /* Extract up to 8 quoted strings ('...' or "...") */
    char quoted[8][64];
    size_t n_quoted = 0;
    for (const char *p = instr_lo; *p && n_quoted < 8u; ) {
        if (*p == '\'' || *p == '"') {
            char qch = *p++;
            const char *end = strchr(p, qch);
            if (end && end > p) {
                size_t len = (size_t)(end - p);
                if (len >= sizeof(quoted[0])) len = sizeof(quoted[0]) - 1u;
                memcpy(quoted[n_quoted], p, len);
                quoted[n_quoted][len] = '\0';
                n_quoted++;
                p = end + 1;
                continue;
            }
        }
        p++;
    }

    /* Extract up to 24 lexical keywords */
    char toks[24][32];
    size_t n_toks = 0;
    for (const char *p = instr_lo; *p && n_toks < 24u; ) {
        while (*p && !isalnum((unsigned char)*p) && *p != '_' && *p != '+' && *p != '-') p++;
        if (!*p) break;
        size_t len = 0;
        while (p[len] && (isalnum((unsigned char)p[len]) || p[len] == '_' || p[len] == '+' || p[len] == '-')) len++;
        if (len >= 2u && len < sizeof(toks[0])) {
            char tmp[32];
            memcpy(tmp, p, len);
            tmp[len] = '\0';
            if (!is_stopword(tmp)) {
                memcpy(toks[n_toks++], tmp, len + 1u);
            }
        }
        p += len;
    }

    typedef struct { uint32_t idx; float score; } Ranked;
    Ranked ranked[ROSIE_SCENE_MAX_NODES];
    size_t n_ranked = 0;

    for (uint32_t i = 0; i < scene->n_nodes; i++) {
        if (!scene->nodes[i].label[0]) continue;
        char lbl[128];
        to_lower_copy(scene->nodes[i].label, lbl, sizeof(lbl));
        float sc = 0.0f;

        for (size_t q = 0; q < n_quoted; q++) {
            if (strcmp(lbl, quoted[q]) == 0) sc += 16.0f;
            else if (strstr(lbl, quoted[q]) || (strlen(lbl) >= 2u && strstr(quoted[q], lbl))) sc += 9.0f;
        }
        for (size_t t = 0; t < n_toks; t++) {
            if (strcmp(lbl, toks[t]) == 0) sc += 6.0f;
            else if (strstr(lbl, toks[t])) sc += contains_word(lbl, toks[t]) ? 3.4f : 2.2f;
        }
        if (sc > 0.0f) {
            float pen = (float)strlen(lbl) * 0.012f;
            if (pen > 1.0f) pen = 1.0f;
            ranked[n_ranked++] = (Ranked){ i, sc - pen };
        }
    }

    /* Simple insertion sort (n_ranked <= 256) */
    for (size_t i = 1; i < n_ranked; i++) {
        Ranked cur = ranked[i];
        size_t j = i;
        while (j > 0u && ranked[j - 1u].score < cur.score) {
            ranked[j] = ranked[j - 1u];
            j--;
        }
        ranked[j] = cur;
    }

    size_t take = (n_ranked < max_out) ? n_ranked : max_out;
    for (size_t i = 0; i < take; i++) node_indices_out[i] = ranked[i].idx;
    return take;
}

bool rosie_cu_ground_is_relative_target(const char *instruction, RosieGroundDir *hint_dir_out) {
    if (hint_dir_out) *hint_dir_out = ROSIE_DIR_NEAR;
    if (!instruction || !*instruction) return false;
    char lo[512];
    to_lower_copy(instruction, lo, sizeof(lo));

    if (strstr(lo, "on the right of") || strstr(lo, "to the right of") || strstr(lo, "right of ")) {
        if (hint_dir_out) *hint_dir_out = ROSIE_DIR_RIGHT;
        return true;
    }
    if (strstr(lo, "on the left of") || strstr(lo, "to the left of") || strstr(lo, "left of ")) {
        if (hint_dir_out) *hint_dir_out = ROSIE_DIR_LEFT;
        return true;
    }
    if (strstr(lo, "above ")) {
        if (hint_dir_out) *hint_dir_out = ROSIE_DIR_ABOVE;
        return true;
    }
    if (strstr(lo, "below ") || strstr(lo, "underneath ")) {
        if (hint_dir_out) *hint_dir_out = ROSIE_DIR_BELOW;
        return true;
    }
    if (strstr(lo, "next to ") || strstr(lo, "beside ") || strstr(lo, "arrow ") ||
        strstr(lo, "funnel") || strstr(lo, "collapse ") || strstr(lo, "expand ") ||
        strstr(lo, "refresh ") || strstr(lo, "clear ") || strstr(lo, "split ") ||
        strstr(lo, "radio button")) {
        if (hint_dir_out) *hint_dir_out = ROSIE_DIR_NEAR;
        return true;
    }
    return false;
}

static RosieGroundDir parse_dir_token(const char *s) {
    if (!s) return ROSIE_DIR_NEAR;
    char lo[32];
    to_lower_copy(s, lo, sizeof(lo));
    if (strstr(lo, "right")) return ROSIE_DIR_RIGHT;
    if (strstr(lo, "left"))  return ROSIE_DIR_LEFT;
    if (strstr(lo, "above") || strstr(lo, "top") || strstr(lo, "up")) return ROSIE_DIR_ABOVE;
    if (strstr(lo, "below") || strstr(lo, "bottom") || strstr(lo, "down") || strstr(lo, "under")) return ROSIE_DIR_BELOW;
    return ROSIE_DIR_NEAR;
}

bool rosie_cu_ground_parse_response(const char *raw_text, RosieGroundParsed *out) {
    if (!raw_text || !out) return false;
    memset(out, 0, sizeof(*out));

    /* 1. Anchor: {"anchor": <id>, "dir": "..."} */
    const char *p = strstr(raw_text, "\"anchor\"");
    if (p) {
        const char *colon = strchr(p + 8, ':');
        if (colon) {
            unsigned long id = strtoul(colon + 1, NULL, 10);
            if (id > 0ul) {
                out->kind = ROSIE_GROUND_ANCHOR;
                out->som_id = (uint32_t)id;
                out->anchor_dir = ROSIE_DIR_NEAR;
                const char *dp = strstr(raw_text, "\"dir\"");
                if (dp) {
                    const char *q1 = strchr(dp + 5, '"');
                    if (q1) out->anchor_dir = parse_dir_token(q1 + 1);
                }
                return true;
            }
        }
    }

    /* 2. SOM: {"som": <id>} */
    p = strstr(raw_text, "\"som\"");
    if (p) {
        const char *colon = strchr(p + 5, ':');
        if (colon) {
            unsigned long id = strtoul(colon + 1, NULL, 10);
            if (id > 0ul) {
                out->kind = ROSIE_GROUND_SOM;
                out->som_id = (uint32_t)id;
                return true;
            }
        }
    }

    /* 3. box_2d or bare [y1, x1, y2, x2] */
    p = strstr(raw_text, "\"box_2d\"");
    const char *br = p ? strchr(p, '[') : strchr(raw_text, '[');
    if (br) {
        float a = 0.0f, b = 0.0f, c = 0.0f, d = 0.0f;
        if (sscanf(br + 1, " %f , %f , %f , %f", &a, &b, &c, &d) == 4) {
            out->kind = ROSIE_GROUND_BOX2D;
            out->y1 = a; out->x1 = b; out->y2 = c; out->x2 = d;
            return true;
        }
    }

    /* 4. {"x": ..., "y": ...} */
    const char *px = strstr(raw_text, "\"x\"");
    const char *py = strstr(raw_text, "\"y\"");
    if (px && py) {
        const char *cx = strchr(px + 3, ':');
        const char *cy = strchr(py + 3, ':');
        if (cx && cy) {
            out->kind = ROSIE_GROUND_XY;
            out->x = strtof(cx + 1, NULL);
            out->y = strtof(cy + 1, NULL);
            return true;
        }
    }

    return false;
}

RosieGroundResult rosie_cu_ground_run(const RosieCuVisionBackend *vision, void *vision_ctx,
                                      const uint8_t *screen_rgb, int32_t W, int32_t H,
                                      const RosieSceneGraph *scene, const char *instruction) {
    RosieGroundResult res;
    memset(&res, 0, sizeof(res));
    if (!vision || !vision->ask_vision || !screen_rgb || W <= 0 || H <= 0 || !instruction) return res;

    /* 1. Build ranked SceneGraph context (top 20 OCR/A11y nodes) */
    uint32_t top_idx[20];
    size_t n_top = scene ? rosie_cu_ground_rank_scene(scene, instruction, top_idx, 20u) : 0u;

    char usr1[3072];
    size_t off = (size_t)snprintf(usr1, sizeof(usr1),
                                  "INSTRUCTION: %s\nDETECTED_OCR_SCENEGRAPH:\n", instruction);
    if (n_top == 0u) {
        off += (size_t)snprintf(usr1 + off, sizeof(usr1) - off, "(no matching OCR text)\n");
    } else {
        for (size_t i = 0; i < n_top && off + 96u < sizeof(usr1); i++) {
            const RosieSceneNode *nd = &scene->nodes[top_idx[i]];
            int nx = (int)(((float)nd->rect.x + (float)nd->rect.w * 0.5f) * 1000.0f / (float)W);
            int ny = (int)(((float)nd->rect.y + (float)nd->rect.h * 0.5f) * 1000.0f / (float)H);
            off += (size_t)snprintf(usr1 + off, sizeof(usr1) - off,
                                    "[%zu] \"%.42s\" @ (x=%d,y=%d)\n", i + 1u, nd->label, nx, ny);
        }
    }
    snprintf(usr1 + off, sizeof(usr1) - off, "Reply JSON only.");

    /* 2. Stage-1 Square-Calibrated Global Pass (1024x1024) */
    const int32_t s1_dim = 1024;
    uint8_t *s1_rgb = (uint8_t *)malloc((size_t)s1_dim * (size_t)s1_dim * 3u);
    if (!s1_rgb) return res;
    rosie_cu_rgb_resize_bilinear(screen_rgb, W, H, s1_rgb, s1_dim, s1_dim);

    char raw1[512] = "";
    bool ok1 = vision->ask_vision(vision_ctx, s1_rgb, s1_dim, s1_dim, k_sys_stage1, usr1, 56, raw1, sizeof(raw1));
    free(s1_rgb);
    res.vision_calls++;

    RosieGroundParsed p1;
    bool has_p1 = ok1 && rosie_cu_ground_parse_response(raw1, &p1);

    /* Guard: if Stage 1 picked SOM on a spatially-relative instruction, auto-promote to Anchor Zoom! */
    RosieGroundDir rel_hint = ROSIE_DIR_NEAR;
    if (has_p1 && p1.kind == ROSIE_GROUND_SOM && p1.som_id >= 1u && p1.som_id <= n_top) {
        if (rosie_cu_ground_is_relative_target(instruction, &rel_hint)) {
            p1.kind = ROSIE_GROUND_ANCHOR;
            p1.anchor_dir = rel_hint;
        } else {
            const RosieSceneNode *nd = &scene->nodes[top_idx[p1.som_id - 1u]];
            res.ok = true;
            res.px = (float)nd->rect.x + (float)nd->rect.w * 0.5f;
            res.py = (float)nd->rect.y + (float)nd->rect.h * 0.5f;
            res.mode = ROSIE_GROUND_MODE_OCR_SOM;
            res.matched_som_id = nd->som_id;
            return res;
        }
    }

    float cx = (float)W * 0.5f;
    float cy = (float)H * 0.5f;
    bool is_anchor = false;

    if (has_p1 && p1.kind == ROSIE_GROUND_ANCHOR && p1.som_id >= 1u && p1.som_id <= n_top) {
        is_anchor = true;
        const RosieSceneNode *nd = &scene->nodes[top_idx[p1.som_id - 1u]];
        cx = (float)nd->rect.x + (float)nd->rect.w * 0.5f;
        cy = (float)nd->rect.y + (float)nd->rect.h * 0.5f;
        float shift = (float)((W < H) ? W : H) * 0.08f;
        if (p1.anchor_dir == ROSIE_DIR_RIGHT) cx += shift;
        else if (p1.anchor_dir == ROSIE_DIR_LEFT) cx -= shift;
        else if (p1.anchor_dir == ROSIE_DIR_ABOVE) cy -= shift;
        else if (p1.anchor_dir == ROSIE_DIR_BELOW) cy += shift;
    } else if (has_p1 && p1.kind == ROSIE_GROUND_BOX2D) {
        cx = ((p1.x1 + p1.x2) * 0.5f) * (float)W / 1000.0f;
        cy = ((p1.y1 + p1.y2) * 0.5f) * (float)H / 1000.0f;
    } else if (has_p1 && p1.kind == ROSIE_GROUND_XY) {
        cx = p1.x * (float)W / 1000.0f;
        cy = p1.y * (float)H / 1000.0f;
    }

    /* 3. Optional Intermediate Coarse-to-Fine Zoom on 2.5K-5K Displays when unanchored */
    int32_t max_wh = (W > H) ? W : H;
    if (max_wh >= 2200 && !is_anchor) {
        int32_t mid_side = (int32_t)((float)max_wh * 0.38f);
        if (mid_side < 960) mid_side = 960;
        if (mid_side > H) mid_side = H;
        RosieCuRect mrect = rosie_cu_ground_clamp_square(W, H, cx, cy, mid_side);
        uint8_t *crop_buf = (uint8_t *)malloc((size_t)mrect.w * (size_t)mrect.h * 3u);
        uint8_t *mid_rgb  = (uint8_t *)malloc(896u * 896u * 3u);
        if (crop_buf && mid_rgb && rosie_cu_rgb_crop(screen_rgb, W, H, mrect, crop_buf)) {
            rosie_cu_rgb_resize_bilinear(crop_buf, mrect.w, mrect.h, mid_rgb, 896, 896);
            char umid[512];
            snprintf(umid, sizeof(umid),
                     "INSTRUCTION: %s\nLocate the exact target in this zoomed region. JSON only.", instruction);
            char raw_mid[256] = "";
            bool ok_m = vision->ask_vision(vision_ctx, mid_rgb, 896, 896, k_sys_zoom, umid, 48, raw_mid, sizeof(raw_mid));
            res.vision_calls++;
            RosieGroundParsed pm;
            if (ok_m && rosie_cu_ground_parse_response(raw_mid, &pm)) {
                if (pm.kind == ROSIE_GROUND_BOX2D) {
                    cx = (float)mrect.x + ((pm.x1 + pm.x2) * 0.5f) * (float)mrect.w / 1000.0f;
                    cy = (float)mrect.y + ((pm.y1 + pm.y2) * 0.5f) * (float)mrect.h / 1000.0f;
                } else if (pm.kind == ROSIE_GROUND_XY) {
                    cx = (float)mrect.x + pm.x * (float)mrect.w / 1000.0f;
                    cy = (float)mrect.y + pm.y * (float)mrect.h / 1000.0f;
                }
            }
        }
        free(crop_buf);
        free(mid_rgb);
    }

    /* 4. Final 1:1 Native-Resolution Square Zoom Crop (768x768) */
    int32_t fine_side = is_anchor ? 480 : ((max_wh <= 2100) ? 520 : 560);
    RosieCuRect frect = rosie_cu_ground_clamp_square(W, H, cx, cy, fine_side);
    uint8_t *fcrop = (uint8_t *)malloc((size_t)frect.w * (size_t)frect.h * 3u);
    uint8_t *frgb  = (uint8_t *)malloc(768u * 768u * 3u);
    if (fcrop && frgb && rosie_cu_rgb_crop(screen_rgb, W, H, frect, fcrop)) {
        rosie_cu_rgb_resize_bilinear(fcrop, frect.w, frect.h, frgb, 768, 768);
        char u2[512];
        snprintf(u2, sizeof(u2),
                 "INSTRUCTION: %s\nLocate the EXACT UI element to click in this 1:1 zoomed view. JSON only.",
                 instruction);
        char raw2[256] = "";
        bool ok2 = vision->ask_vision(vision_ctx, frgb, 768, 768, k_sys_zoom, u2, 48, raw2, sizeof(raw2));
        res.vision_calls++;
        RosieGroundParsed p2;
        if (ok2 && rosie_cu_ground_parse_response(raw2, &p2)) {
            if (p2.kind == ROSIE_GROUND_BOX2D) {
                res.ok = true;
                res.px = (float)frect.x + ((p2.x1 + p2.x2) * 0.5f) * (float)frect.w / 1000.0f;
                res.py = (float)frect.y + ((p2.y1 + p2.y2) * 0.5f) * (float)frect.h / 1000.0f;
                res.mode = is_anchor ? ROSIE_GROUND_MODE_ANCHOR_ZOOM : ROSIE_GROUND_MODE_ZOOM_BOX;
                free(fcrop);
                free(frgb);
                return res;
            }
            if (p2.kind == ROSIE_GROUND_XY) {
                res.ok = true;
                res.px = (float)frect.x + p2.x * (float)frect.w / 1000.0f;
                res.py = (float)frect.y + p2.y * (float)frect.h / 1000.0f;
                res.mode = is_anchor ? ROSIE_GROUND_MODE_ANCHOR_ZOOM : ROSIE_GROUND_MODE_ZOOM_BOX;
                free(fcrop);
                free(frgb);
                return res;
            }
        }
    }
    free(fcrop);
    free(frgb);

    res.ok = has_p1;
    res.px = cx;
    res.py = cy;
    res.mode = ROSIE_GROUND_MODE_S1_FALLBACK;
    return res;
}

const char *rosie_cu_ground_mode_name(RosieGroundMode mode) {
    switch (mode) {
        case ROSIE_GROUND_MODE_OCR_SOM:     return "ocr-som";
        case ROSIE_GROUND_MODE_ANCHOR_ZOOM: return "anc-zoom";
        case ROSIE_GROUND_MODE_ZOOM_BOX:    return "zoom-box";
        case ROSIE_GROUND_MODE_S1_FALLBACK: return "s1-fallback";
        default:                            return "fail";
    }
}
