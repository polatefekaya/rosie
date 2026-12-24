/* Pure C17 Universal Semantic Scene Graph Implementation (Block 3). */
#include "core/rosie_cu_scene.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

const char *rosie_ui_role_name(RosieUiRole role) {
    switch (role) {
        case ROSIE_ROLE_WINDOW:      return "Window";
        case ROSIE_ROLE_BUTTON:      return "Button";
        case ROSIE_ROLE_TEXT_INPUT:  return "Input";
        case ROSIE_ROLE_TEXT_BLOCK:  return "Text";
        case ROSIE_ROLE_LIST_ITEM:   return "Item";
        case ROSIE_ROLE_MENU_ITEM:   return "Menu";
        case ROSIE_ROLE_TAB:         return "Tab";
        case ROSIE_ROLE_CHECKBOX:    return "Check";
        case ROSIE_ROLE_LINK:        return "Link";
        case ROSIE_ROLE_IMAGE:       return "Image";
        case ROSIE_ROLE_VISUAL_BLOB: return "Region";
        default:                     return "Node";
    }
}

void rosie_scene_init(RosieSceneGraph *g, uint64_t win_id, int32_t w, int32_t h,
                      const char *app_id, const char *title, uint64_t now_us) {
    if (!g) return;
    memset(g, 0, sizeof(*g));
    g->win_id = win_id;
    g->width = w;
    g->height = h;
    g->timestamp_us = now_us;
    if (app_id) snprintf(g->app_id, sizeof(g->app_id), "%s", app_id);
    if (title)  snprintf(g->title, sizeof(g->title), "%s", title);
}

static float scene_rect_iou(RosieCuRect a, RosieCuRect b) {
    int32_t x0 = a.x > b.x ? a.x : b.x;
    int32_t y0 = a.y > b.y ? a.y : b.y;
    int32_t x1 = (a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int32_t y1 = (a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return 0.0f;
    float inter = (float)(x1 - x0) * (float)(y1 - y0);
    float ua = (float)(a.w > 0 ? a.w : 0) * (float)(a.h > 0 ? a.h : 0);
    float ub = (float)(b.w > 0 ? b.w : 0) * (float)(b.h > 0 ? b.h : 0);
    float uni = ua + ub - inter;
    return uni > 0.0f ? (inter / uni) : 0.0f;
}

static bool rect_contains(RosieCuRect outer, RosieCuRect inner) {
    if (outer.w <= inner.w && outer.h <= inner.h) return false;
    return inner.x >= outer.x - 2 && inner.y >= outer.y - 2 &&
           (inner.x + inner.w) <= (outer.x + outer.w + 2) &&
           (inner.y + inner.h) <= (outer.y + outer.h + 2);
}

int32_t rosie_scene_upsert_node(RosieSceneGraph *g, const RosieSceneNode *cand, float merge_iou) {
    if (!g || !cand || cand->rect.w <= 0 || cand->rect.h <= 0) return -1;
    if (merge_iou <= 0.0f) merge_iou = 0.55f;

    /* Search for an overlapping existing node to fuse across modalities (A11y + OCR + Visual) */
    int32_t best = -1;
    float best_iou = merge_iou;
    for (uint32_t i = 0; i < g->n_nodes; i++) {
        float iou = scene_rect_iou(g->nodes[i].rect, cand->rect);
        if (iou >= best_iou) {
            best_iou = iou;
            best = (int32_t)i;
        }
    }

    if (best >= 0) {
        RosieSceneNode *dst = &g->nodes[best];
        dst->source_mask |= cand->source_mask;
        dst->state_flags |= cand->state_flags;
        /* Bridge/A11y metadata takes precedence for role/box; OCR fills missing labels cleanly */
        if ((cand->source_mask & (ROSIE_SRC_BRIDGE | ROSIE_SRC_A11Y)) &&
            !(dst->source_mask & (ROSIE_SRC_BRIDGE | ROSIE_SRC_A11Y))) {
            if (cand->role != ROSIE_ROLE_UNKNOWN) dst->role = cand->role;
            dst->rect = cand->rect;
        } else if (dst->role == ROSIE_ROLE_UNKNOWN || dst->role == ROSIE_ROLE_VISUAL_BLOB) {
            if (cand->role != ROSIE_ROLE_UNKNOWN) dst->role = cand->role;
        }
        if (cand->bridge_elem_id > 0u) dst->bridge_elem_id = cand->bridge_elem_id;
        if (dst->label[0] == '\0' && cand->label[0] != '\0') {
            snprintf(dst->label, sizeof(dst->label), "%s", cand->label);
        }
        if (cand->value[0] != '\0' && (dst->value[0] == '\0' || (cand->source_mask & ROSIE_SRC_BRIDGE))) {
            snprintf(dst->value, sizeof(dst->value), "%s", cand->value);
        }
        if (cand->track_id > 0u) dst->track_id = cand->track_id;
        if (cand->dhash64 != 0ULL && dst->dhash64 == 0ULL) dst->dhash64 = cand->dhash64;
        if (cand->confidence > dst->confidence) dst->confidence = cand->confidence;
        if (cand->last_seen_us > dst->last_seen_us) dst->last_seen_us = cand->last_seen_us;
        return best;
    }

    if (g->n_nodes >= ROSIE_SCENE_MAX_NODES) return -1;
    int32_t idx = (int32_t)g->n_nodes++;
    g->nodes[idx] = *cand;
    g->nodes[idx].som_id = (uint32_t)(idx + 1);
    if (g->nodes[idx].last_seen_us == 0u) g->nodes[idx].last_seen_us = g->timestamp_us;
    return idx;
}

static uint64_t fnv_str(uint64_t h, const char *s) {
    if (!s) return h;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
    }
    return h;
}

void rosie_scene_finalize(RosieSceneGraph *g, const RosieCuTileEngine *tiles,
                          const RosieCuTracker *trk) {
    if (!g) return;

    /* 1. Fuse live OC-SORT/Tier-3 moving tracks onto matching scene nodes (or add visual blobs) */
    if (trk) {
        for (uint32_t i = 0; i < trk->n_tracks; i++) {
            const RosieCuTrack *t = &trk->tracks[i];
            if (t->state == ROSIE_TRACK_LOST) continue;
            RosieCuRect tr = {
                (int32_t)(t->cx - t->w * 0.5f),
                (int32_t)(t->cy - t->h * 0.5f),
                (int32_t)t->w, (int32_t)t->h
            };
            RosieSceneNode cand;
            memset(&cand, 0, sizeof(cand));
            cand.track_id = t->track_id;
            cand.role = ROSIE_ROLE_VISUAL_BLOB;
            cand.rect = tr;
            cand.dhash64 = t->center_dhash;
            cand.confidence = t->confidence;
            cand.source_mask = ROSIE_SRC_VISUAL;
            cand.state_flags = (t->state == ROSIE_TRACK_OCCLUDED)
                               ? ROSIE_UI_STATE_OCCLUDED : ROSIE_UI_STATE_VISIBLE;
            cand.last_seen_us = t->last_update_us;
            rosie_scene_upsert_node(g, &cand, 0.35f);
        }
    }

    /* 2. Anchor dHash + Highlight-Bar Selected Row Detection from GPU Tile Engine!
     *    In TUI / custom lists where AT-SPI2 lacks SELECTED state, the highlighted row has
     *    a noticeably distinct tile dominant_rgba / higher luma contrast vs sibling list items. */
    g->selected_list_som_id = 0;
    if (tiles && tiles->cells) {
        uint32_t list_indices[64];
        uint32_t n_list = 0;
        double mean_luma = 0.0;

        for (uint32_t i = 0; i < g->n_nodes; i++) {
            RosieSceneNode *n = &g->nodes[i];
            int32_t cx = n->rect.x + n->rect.w / 2;
            int32_t cy = n->rect.y + n->rect.h / 2;
            const RosieTileCell *cell = rosie_cu_tiles_get(tiles, cx / tiles->tile_size,
                                                           cy / tiles->tile_size);
            if (cell) {
                uint32_t slot = (cell->ring_head + ROSIE_TILE_RING_LEN - 1u) % ROSIE_TILE_RING_LEN;
                if (n->dhash64 == 0ULL) n->dhash64 = cell->dhash_ring[slot];
                if ((n->role == ROSIE_ROLE_LIST_ITEM || n->role == ROSIE_ROLE_MENU_ITEM) &&
                    n_list < 64u) {
                    list_indices[n_list++] = i;
                    mean_luma += (double)cell->luma_mean;
                }
            }
            if ((n->state_flags & ROSIE_UI_STATE_SELECTED) && g->selected_list_som_id == 0) {
                g->selected_list_som_id = (int32_t)n->som_id;
            }
        }

        /* Outlier highlight-bar detection across >= 3 list/menu items when OS didn't flag SELECTED */
        if (g->selected_list_som_id == 0 && n_list >= 3u) {
            mean_luma /= (double)n_list;
            double best_diff = 22.0; /* minimum contrast delta for an accent highlight bar */
            int32_t best_idx = -1;
            for (uint32_t k = 0; k < n_list; k++) {
                RosieSceneNode *n = &g->nodes[list_indices[k]];
                const RosieTileCell *cell = rosie_cu_tiles_get(
                    tiles, (n->rect.x + n->rect.w / 2) / tiles->tile_size,
                    (n->rect.y + n->rect.h / 2) / tiles->tile_size);
                if (!cell) continue;
                double diff = fabs((double)cell->luma_mean - mean_luma);
                if (diff > best_diff) {
                    best_diff = diff;
                    best_idx = (int32_t)list_indices[k];
                }
            }
            if (best_idx >= 0) {
                g->nodes[best_idx].state_flags |= ROSIE_UI_STATE_SELECTED;
                g->selected_list_som_id = (int32_t)g->nodes[best_idx].som_id;
            }
        }
    }

    /* 3. Re-assign clean 1-based Set-of-Mark IDs & build spatial containment edges */
    g->n_edges = 0u;
    for (uint32_t i = 0; i < g->n_nodes; i++) {
        g->nodes[i].som_id = i + 1u;
    }
    for (uint32_t i = 0; i < g->n_nodes && g->n_edges < ROSIE_SCENE_MAX_EDGES; i++) {
        for (uint32_t j = 0; j < g->n_nodes && g->n_edges < ROSIE_SCENE_MAX_EDGES; j++) {
            if (i == j) continue;
            if (rect_contains(g->nodes[i].rect, g->nodes[j].rect)) {
                g->edges[g->n_edges++] = (RosieSceneEdge){
                    (uint16_t)i, (uint16_t)j, ROSIE_EDGE_CONTAINS
                };
            }
        }
    }

    /* 4. Deterministic structural hash (roles + labels + states + url; immune to animations!) */
    uint64_t h = 14695981039346656037ULL;
    h = fnv_str(h, g->app_id);
    h = fnv_str(h, g->title);
    h = fnv_str(h, g->url);
    h ^= (uint64_t)(g->active_editable ? 1u : 0u);
    h *= 1099511628211ULL;
    for (uint32_t i = 0; i < g->n_nodes; i++) {
        const RosieSceneNode *n = &g->nodes[i];
        if (n->role == ROSIE_ROLE_VISUAL_BLOB && n->label[0] == '\0') continue;
        h ^= (uint64_t)n->role;        h *= 1099511628211ULL;
        h ^= (uint64_t)n->state_flags; h *= 1099511628211ULL;
        h = fnv_str(h, n->label);
        h = fnv_str(h, n->value);
    }
    g->structural_hash = h;
}

const RosieSceneNode *rosie_scene_find_som(const RosieSceneGraph *g, uint32_t som_id) {
    if (!g || som_id == 0u || som_id > g->n_nodes) return NULL;
    return &g->nodes[som_id - 1u];
}

static bool contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t k = 0;
        while (k < nlen && p[k] &&
               tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k])) {
            k++;
        }
        if (k == nlen) return true;
    }
    return false;
}

const RosieSceneNode *rosie_scene_find_label(const RosieSceneGraph *g, const char *needle,
                                             RosieUiRole role_filter) {
    if (!g || !needle || !*needle) return NULL;
    for (uint32_t i = 0; i < g->n_nodes; i++) {
        const RosieSceneNode *n = &g->nodes[i];
        if (role_filter != ROSIE_ROLE_UNKNOWN && n->role != role_filter) continue;
        if (contains_ci(n->label, needle) || contains_ci(n->value, needle)) return n;
    }
    return NULL;
}

size_t rosie_scene_format_compact(const RosieSceneGraph *g, char *out, size_t out_cap) {
    if (!g || !out || out_cap == 0u) return 0u;
    size_t pos = 0u;
    int w = snprintf(out, out_cap, "WIN[%s] \"%s\"%s%s (%dx%d) nodes=%u:\n",
                     g->app_id[0] ? g->app_id : "unknown", g->title,
                     g->url[0] ? " url=" : "", g->url[0] ? g->url : "",
                     g->width, g->height, g->n_nodes);
    if (w < 0) return 0u;
    pos = ((size_t)w < out_cap) ? (size_t)w : (out_cap - 1u);

    for (uint32_t i = 0; i < g->n_nodes && pos + 64u < out_cap; i++) {
        const RosieSceneNode *n = &g->nodes[i];
        const char *sel = (n->state_flags & ROSIE_UI_STATE_SELECTED) ? " *SEL" : "";
        const char *foc = (n->state_flags & ROSIE_UI_STATE_FOCUSED)  ? " *FOC" : "";
        const char *occ = (n->state_flags & ROSIE_UI_STATE_OCCLUDED) ? " *OCC" : "";
        int nwr = snprintf(out + pos, out_cap - pos, "[%u] %s \"%s\" (%d,%d %dx%d)%s%s%s\n",
                           n->som_id, rosie_ui_role_name(n->role),
                           n->label[0] ? n->label : n->value,
                           n->rect.x, n->rect.y, n->rect.w, n->rect.h, sel, foc, occ);
        if (nwr <= 0) break;
        pos += ((size_t)nwr < (out_cap - pos)) ? (size_t)nwr : (out_cap - pos - 1u);
    }
    out[pos] = '\0';
    return pos;
}
