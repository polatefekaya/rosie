/* Pure C17 Universal OS Tool Registry & Active-Perception Toolbelt (`RosieCuToolbelt`). */
#include "core/rosie_cu_tools.h"

#include "core/rosie_cu_reid.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rosie_cu_tools_init(RosieCuToolbelt *tb, const RosieCuToolHost *host, void *host_ctx,
                         RosieCuTileEngine *tiles, RosieCuTracker *tracker,
                         RosieCuMemory *mem, RosieCuExecutor *exec) {
    if (!tb) return;
    memset(tb, 0, sizeof(*tb));
    tb->host     = host;
    tb->host_ctx = host_ctx;
    tb->tiles    = tiles;
    tb->tracker  = tracker;
    tb->mem      = mem;
    tb->exec     = exec;
}

static void lower_str(const char *s, char *dst, size_t cap) {
    size_t i = 0;
    while (s && s[i] && i + 1u < cap) {
        dst[i] = (char)tolower((unsigned char)s[i]);
        i++;
    }
    dst[i] = '\0';
}

static const char *quadrant_name(float cx, float cy, int32_t W, int32_t H) {
    if (W <= 0 || H <= 0) return "center";
    float nx = cx / (float)W;
    float ny = cy / (float)H;
    if (nx >= 0.33f && nx <= 0.67f && ny >= 0.33f && ny <= 0.67f) return "center";
    if (ny < 0.5f) return (nx < 0.5f) ? "top-left" : "top-right";
    return (nx < 0.5f) ? "bottom-left" : "bottom-right";
}

static bool ingest_frame_into_tiles(RosieCuTileEngine *tiles, const uint8_t *rgba,
                                    int32_t W, int32_t H, int32_t stride, uint64_t ts_us) {
    if (!tiles || !rgba || W <= 0 || H <= 0) return false;
    if (tiles->width != W || tiles->height != H || !tiles->cells) {
        rosie_cu_tiles_free(tiles);
        if (!rosie_cu_tiles_init(tiles, W, H)) return false;
    }
    size_t n_tiles = (size_t)tiles->cols * (size_t)tiles->rows;
    RosieCuTileHash *hashes = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
    if (!hashes) return false;

    rosie_cu_tiles_hash_rgba(rgba, W, H, stride, NULL, 0u, hashes, n_tiles);
    RosieCuFrameMeta meta;
    memset(&meta, 0, sizeof(meta));
    meta.frame_seq    = tiles->frame_count + 1ULL;
    meta.timestamp_us = ts_us;
    meta.width        = W;
    meta.height       = H;
    meta.grid_cols    = tiles->cols;
    meta.grid_rows    = tiles->rows;
    rosie_cu_tiles_update(tiles, &meta, hashes, n_tiles);
    free(hashes);
    return true;
}

static RosieCuRect compute_dirty_bbox(const RosieCuTileEngine *tiles, int32_t W, int32_t H,
                                      uint32_t *dirty_cnt_out) {
    int32_t minx = W, miny = H, maxx = 0, maxy = 0;
    uint32_t dirty = 0u;
    int32_t n = tiles->cols * tiles->rows;
    for (int32_t i = 0; i < n; i++) {
        if (!tiles->cells[i].dirty_this_frame) continue;
        int32_t tx = (i % tiles->cols) * ROSIE_CU_TILE_SIZE;
        int32_t ty = (i / tiles->cols) * ROSIE_CU_TILE_SIZE;
        int32_t tx2 = (tx + ROSIE_CU_TILE_SIZE > W) ? W : (tx + ROSIE_CU_TILE_SIZE);
        int32_t ty2 = (ty + ROSIE_CU_TILE_SIZE > H) ? H : (ty + ROSIE_CU_TILE_SIZE);
        if (tx < minx) minx = tx;
        if (ty < miny) miny = ty;
        if (tx2 > maxx) maxx = tx2;
        if (ty2 > maxy) maxy = ty2;
        dirty++;
    }
    if (dirty_cnt_out) *dirty_cnt_out = dirty;
    if (dirty > 0u && maxx > minx && maxy > miny) {
        return (RosieCuRect){ minx, miny, maxx - minx, maxy - miny };
    }
    return (RosieCuRect){ 0, 0, 0, 0 };
}

size_t rosie_cu_tool_find_text(const RosieSceneGraph *scene, const char *query,
                               RosieFindTextHit *hits_out, size_t max_hits) {
    if (!scene || !query || !*query || !hits_out || max_hits == 0u) return 0u;

    char qlo[128];
    lower_str(query, qlo, sizeof(qlo));

    RosieFindTextHit tmp[ROSIE_SCENE_MAX_NODES];
    size_t n = 0;

    for (uint32_t i = 0; i < scene->n_nodes; i++) {
        const RosieSceneNode *nd = &scene->nodes[i];
        if (!nd->label[0]) continue;
        char llo[128];
        lower_str(nd->label, llo, sizeof(llo));

        float sc = 0.0f;
        if (strcmp(llo, qlo) == 0) sc = 10.0f;
        else if (strstr(llo, qlo)) sc = 6.0f;
        else if (strlen(llo) >= 3u && strstr(qlo, llo)) sc = 3.5f;

        if (sc > 0.0f) {
            float cx = (float)nd->rect.x + (float)nd->rect.w * 0.5f;
            float cy = (float)nd->rect.y + (float)nd->rect.h * 0.5f;
            RosieFindTextHit h;
            memset(&h, 0, sizeof(h));
            h.som_id   = nd->som_id;
            h.rect     = nd->rect;
            h.quadrant = quadrant_name(cx, cy, scene->width, scene->height);
            h.score    = sc - ((float)strlen(llo) * 0.01f);
            snprintf(h.text, sizeof(h.text), "%s", nd->label);
            tmp[n++] = h;
        }
    }

    for (size_t i = 1; i < n; i++) {
        RosieFindTextHit cur = tmp[i];
        size_t j = i;
        while (j > 0u && tmp[j - 1u].score < cur.score) {
            tmp[j] = tmp[j - 1u];
            j--;
        }
        tmp[j] = cur;
    }

    size_t take = (n < max_hits) ? n : max_hits;
    memcpy(hits_out, tmp, take * sizeof(RosieFindTextHit));
    return take;
}

RosieParallaxResult rosie_cu_tool_parallax_combine(float x1, float y1, float x2, float y2,
                                                   float agree_px) {
    RosieParallaxResult r;
    float d = hypotf(x2 - x1, y2 - y1);
    r.divergence_px = d;
    r.agreed = (d <= agree_px);
    if (r.agreed) {
        r.px = (x1 + x2) * 0.5f;
        r.py = (y1 + y2) * 0.5f;
    } else {
        r.px = x2;
        r.py = y2;
    }
    return r;
}

const RosieIconAtlasEntry *rosie_cu_atlas_lookup(const RosieIconAtlas *atlas,
                                                 const char *app_id, uint64_t dhash64) {
    if (!atlas || dhash64 == 0ULL) return NULL;
    const RosieIconAtlasEntry *best = NULL;
    uint32_t best_dist = 9u;
    for (uint32_t i = 0; i < atlas->count; i++) {
        const RosieIconAtlasEntry *e = &atlas->entries[i];
        if (app_id && *app_id && e->app_id[0] && strcmp(e->app_id, app_id) != 0) continue;
        uint32_t d = rosie_cu_hamming64(e->icon_dhash64, dhash64);
        if (d < best_dist) {
            best_dist = d;
            best = e;
        }
    }
    return best;
}

static void atlas_upsert(RosieIconAtlas *atlas, const char *app_id, uint64_t dhash64,
                         const char *tooltip, int32_t x, int32_t y) {
    if (!atlas || dhash64 == 0ULL || !tooltip || !*tooltip) return;
    for (uint32_t i = 0; i < atlas->count; i++) {
        RosieIconAtlasEntry *e = &atlas->entries[i];
        if (rosie_cu_hamming64(e->icon_dhash64, dhash64) <= 6u &&
            (!app_id || !*app_id || strcmp(e->app_id, app_id) == 0)) {
            snprintf(e->tooltip, sizeof(e->tooltip), "%s", tooltip);
            e->last_x = x; e->last_y = y; e->hits++;
            return;
        }
    }
    uint32_t slot = (atlas->count < ROSIE_ICON_ATLAS_MAX) ? atlas->count++ : (ROSIE_ICON_ATLAS_MAX - 1u);
    RosieIconAtlasEntry *e = &atlas->entries[slot];
    memset(e, 0, sizeof(*e));
    snprintf(e->app_id, sizeof(e->app_id), "%s", app_id ? app_id : "");
    e->icon_dhash64 = dhash64;
    snprintf(e->tooltip, sizeof(e->tooltip), "%s", tooltip);
    e->last_x = x; e->last_y = y; e->hits = 1u;
}

static uint64_t icon_dhash_at(const uint8_t *rgba, int32_t W, int32_t H, int32_t stride,
                              int32_t cx, int32_t cy) {
    RosieCuRect roi = { cx - 14, cy - 14, 28, 28 };
    if (roi.x < 0) roi.x = 0;
    if (roi.y < 0) roi.y = 0;
    if (roi.x + roi.w > W) roi.w = W - roi.x;
    if (roi.y + roi.h > H) roi.h = H - roi.y;
    if (roi.w < 8 || roi.h < 8) return 0ULL;
    RosieCuPatchDesc sig;
    if (!rosie_cu_reid_extract(rgba, W, H, stride, roi, &sig)) return 0ULL;
    return sig.grad_dhash ? sig.grad_dhash : sig.brief[0];
}

/* Compute exact same perceptual icon dHash directly on an RGB888 frame (zero full-frame conversion!). */
static uint64_t icon_dhash_at_rgb(const uint8_t *rgb, int32_t W, int32_t H, int32_t cx, int32_t cy) {
    if (!rgb || W <= 0 || H <= 0) return 0ULL;
    RosieCuRect roi = { cx - 14, cy - 14, 28, 28 };
    if (roi.x < 0) roi.x = 0;
    if (roi.y < 0) roi.y = 0;
    if (roi.x + roi.w > W) roi.w = W - roi.x;
    if (roi.y + roi.h > H) roi.h = H - roi.y;
    if (roi.w < 8 || roi.h < 8 || roi.w > 28 || roi.h > 28) return 0ULL;
    uint8_t patch[28u * 28u * 4u];
    for (int32_t y = 0; y < roi.h; y++) {
        const uint8_t *src = rgb + ((size_t)(roi.y + y) * (size_t)W + (size_t)roi.x) * 3u;
        uint8_t       *dst = patch + (size_t)y * (size_t)roi.w * 4u;
        for (int32_t x = 0; x < roi.w; x++) {
            dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = 255u;
            src += 3; dst += 4;
        }
    }
    RosieCuPatchDesc sig;
    RosieCuRect local = { 0, 0, roi.w, roi.h };
    if (!rosie_cu_reid_extract(patch, roi.w, roi.h, roi.w * 4, local, &sig)) return 0ULL;
    return sig.grad_dhash ? sig.grad_dhash : sig.brief[0];
}

bool rosie_cu_atlas_find_by_query(const RosieIconAtlas *atlas, const char *app_id,
                                  const char *instruction,
                                  const uint8_t *rgb, int32_t W, int32_t H,
                                  int32_t *x_out, int32_t *y_out, float *score_out) {
    if (score_out) *score_out = 0.0f;
    if (!atlas || atlas->count == 0u || !instruction || !*instruction ||
        !rgb || W <= 0 || H <= 0 || !x_out || !y_out) {
        return false;
    }
    float best_sc = 0.0f;
    const RosieIconAtlasEntry *best = NULL;
    for (uint32_t i = 0; i < atlas->count; i++) {
        const RosieIconAtlasEntry *e = &atlas->entries[i];
        if (!e->tooltip[0] || e->icon_dhash64 == 0ULL) continue;
        if (app_id && *app_id && e->app_id[0] && strcmp(e->app_id, app_id) != 0) continue;
        if (e->last_x < 0 || e->last_x >= W || e->last_y < 0 || e->last_y >= H) continue;
        float sc = rosie_cu_ground_score_tooltip(instruction, e->tooltip);
        if (sc < 0.70f || sc <= best_sc) continue;
        /* Live visual guard: verify exact non-flat icon patch is still present at (last_x, last_y)! */
        uint64_t live_dh = icon_dhash_at_rgb(rgb, W, H, e->last_x, e->last_y);
        if (live_dh != 0ULL && live_dh != UINT64_MAX &&
            rosie_cu_hamming64(live_dh, e->icon_dhash64) <= 4u) {
            best_sc = sc;
            best = e;
        }
    }
    if (!best) return false;
    *x_out = best->last_x;
    *y_out = best->last_y;
    if (score_out) *score_out = best_sc;
    return true;
}

static uint32_t atlas_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

typedef struct {
    char     magic[4]; /* "RINA" */
    uint32_t version;  /* 1 */
    uint32_t count;
    uint32_t crc32;
} RosieIconAtlasDiskHdr;

bool rosie_cu_atlas_save(const RosieIconAtlas *atlas, const char *path) {
    if (!atlas || !path || !*path) return false;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;

    uint32_t cnt = (atlas->count <= ROSIE_ICON_ATLAS_MAX) ? atlas->count : ROSIE_ICON_ATLAS_MAX;
    size_t body_bytes = (size_t)cnt * sizeof(RosieIconAtlasEntry);
    RosieIconAtlasDiskHdr hdr;
    memcpy(hdr.magic, "RINA", 4u);
    hdr.version = 1u;
    hdr.count   = cnt;
    hdr.crc32   = atlas_crc32((const uint8_t *)atlas->entries, body_bytes);

    bool ok = (fwrite(&hdr, sizeof(hdr), 1u, f) == 1u) &&
              (body_bytes == 0u || fwrite(atlas->entries, 1u, body_bytes, f) == body_bytes);
    if (fclose(f) != 0) ok = false;
    if (!ok) { remove(tmp); return false; }
    if (rename(tmp, path) != 0) { remove(tmp); return false; }
    return true;
}

bool rosie_cu_atlas_load(RosieIconAtlas *atlas, const char *path) {
    if (!atlas || !path || !*path) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    RosieIconAtlasDiskHdr hdr;
    if (fread(&hdr, sizeof(hdr), 1u, f) != 1u ||
        memcmp(hdr.magic, "RINA", 4u) != 0 ||
        hdr.version != 1u ||
        hdr.count > ROSIE_ICON_ATLAS_MAX) {
        fclose(f);
        return false;
    }
    RosieIconAtlasEntry tmp_ent[ROSIE_ICON_ATLAS_MAX];
    size_t body_bytes = (size_t)hdr.count * sizeof(RosieIconAtlasEntry);
    bool ok = (body_bytes == 0u || fread(tmp_ent, 1u, body_bytes, f) == body_bytes);
    fclose(f);
    if (!ok || atlas_crc32((const uint8_t *)tmp_ent, body_bytes) != hdr.crc32) {
        return false;
    }
    memset(atlas, 0, sizeof(*atlas));
    if (body_bytes > 0u) memcpy(atlas->entries, tmp_ent, body_bytes);
    atlas->count = hdr.count;
    return true;
}

RosieDiffResult rosie_cu_tool_diff_after_action(RosieCuToolbelt *tb) {
    RosieDiffResult out;
    memset(&out, 0, sizeof(out));
    if (!tb || !tb->host || !tb->host->capture_frame || !tb->tiles) return out;

    const uint8_t *rgba = NULL;
    int32_t W = 0, H = 0, stride = 0;
    uint64_t ts = 0;
    if (!tb->host->capture_frame(tb->host_ctx, &rgba, &W, &H, &stride, &ts) || !rgba) return out;
    if (!ingest_frame_into_tiles(tb->tiles, rgba, W, H, stride, ts)) return out;
    tb->diff_checks++;

    uint32_t dirty = 0u;
    out.changed_bbox   = compute_dirty_bbox(tb->tiles, W, H, &dirty);
    out.dirty_tiles    = dirty;
    out.semantic_tiles = tb->tiles->n_semantic;
    out.changed        = (dirty > 0u || tb->tiles->n_semantic > 0u);
    return out;
}

RosieHoverProbeResult rosie_cu_tool_hover_probe(RosieCuToolbelt *tb, const char *app_id,
                                                int32_t x, int32_t y, uint32_t dwell_ms) {
    RosieHoverProbeResult res;
    memset(&res, 0, sizeof(res));
    if (!tb || !tb->host || !tb->host->capture_frame || !tb->tiles) return res;

    const uint8_t *rgba0 = NULL;
    int32_t W = 0, H = 0, stride = 0;
    uint64_t ts0 = 0;
    if (!tb->host->capture_frame(tb->host_ctx, &rgba0, &W, &H, &stride, &ts0) || !rgba0) return res;
    if (!ingest_frame_into_tiles(tb->tiles, rgba0, W, H, stride, ts0)) return res;

    uint64_t dh = icon_dhash_at(rgba0, W, H, stride, x, y);
    res.icon_dhash64 = dh;

    const RosieIconAtlasEntry *cached = rosie_cu_atlas_lookup(&tb->icon_atlas, app_id, dh);
    if (cached) {
        tb->atlas_hits++;
        res.found = true;
        res.from_atlas_cache = true;
        snprintf(res.tooltip, sizeof(res.tooltip), "%s", cached->tooltip);
        return res;
    }

    if (!tb->host->move_pointer || !tb->host->move_pointer(tb->host_ctx, x, y)) return res;
    if (tb->host->sleep_ms) tb->host->sleep_ms(tb->host_ctx, dwell_ms > 0u ? dwell_ms : 350u);
    tb->hover_probes++;

    const uint8_t *rgba1 = NULL;
    uint64_t ts1 = 0;
    if (!tb->host->capture_frame(tb->host_ctx, &rgba1, &W, &H, &stride, &ts1) || !rgba1) return res;
    if (!ingest_frame_into_tiles(tb->tiles, rgba1, W, H, stride, ts1)) return res;

    uint32_t dirty = 0u;
    res.popup_rect = compute_dirty_bbox(tb->tiles, W, H, &dirty);
    if (dirty == 0u || res.popup_rect.w <= 0 || res.popup_rect.h <= 0) return res;

    if (tb->host->ocr_roi) {
        RosieSceneGraph tip_sc;
        rosie_scene_init(&tip_sc, 0u, W, H, app_id ? app_id : "", "tooltip", ts1);
        uint32_t n_ocr = tb->host->ocr_roi(tb->host_ctx, rgba1, W, H, stride, res.popup_rect, &tip_sc);
        if (n_ocr > 0u && tip_sc.n_nodes > 0u && tip_sc.nodes[0].label[0]) {
            res.found = true;
            snprintf(res.tooltip, sizeof(res.tooltip), "%s", tip_sc.nodes[0].label);
            atlas_upsert(&tb->icon_atlas, app_id, dh, res.tooltip, x, y);
        }
    }
    return res;
}

size_t rosie_cu_tool_read_a11y(RosieCuToolbelt *tb, RosieCuRect roi, char *out, size_t out_cap) {
    if (!tb || !tb->host || !tb->host->a11y_roi || !out || out_cap == 0u) return 0u;
    out[0] = '\0';
    RosieSceneGraph sc;
    rosie_scene_init(&sc, 0u, 1920, 1080, "", "a11y", 0u);
    if (!tb->host->a11y_roi(tb->host_ctx, roi, &sc)) return 0u;
    rosie_scene_finalize(&sc, NULL, NULL);
    return rosie_scene_format_compact(&sc, out, out_cap);
}

RosieScrollUntilResult rosie_cu_tool_scroll_until(RosieCuToolbelt *tb, const char *query,
                                                  int32_t anchor_x, int32_t anchor_y,
                                                  int32_t wheel_dy, uint32_t max_steps) {
    RosieScrollUntilResult res;
    memset(&res, 0, sizeof(res));
    if (!tb || !tb->host || !tb->host->capture_frame || !tb->tiles || !query || !*query) return res;
    if (max_steps == 0u) max_steps = 8u;

    for (uint32_t step = 0; step <= max_steps; step++) {
        const uint8_t *rgba = NULL;
        int32_t W = 0, H = 0, stride = 0;
        uint64_t ts = 0;
        if (!tb->host->capture_frame(tb->host_ctx, &rgba, &W, &H, &stride, &ts) || !rgba) break;
        if (!ingest_frame_into_tiles(tb->tiles, rgba, W, H, stride, ts)) break;

        if (step > 0u) {
            res.steps_taken++;
            res.total_scroll_dy += tb->tiles->scroll_dy_px;
            if (tb->tiles->n_dirty == 0u && tb->tiles->scroll_dy_px == 0) {
                res.hit_end = true;
                break;
            }
        }

        if (tb->host->ocr_roi) {
            RosieSceneGraph sc;
            rosie_scene_init(&sc, 0u, W, H, "", "scroll", ts);
            RosieCuRect full = { 0, 0, W, H };
            tb->host->ocr_roi(tb->host_ctx, rgba, W, H, stride, full, &sc);
            rosie_scene_finalize(&sc, NULL, NULL);
            RosieFindTextHit hit;
            if (rosie_cu_tool_find_text(&sc, query, &hit, 1u) > 0u) {
                res.found       = true;
                res.target_rect = hit.rect;
                snprintf(res.matched_text, sizeof(res.matched_text), "%s", hit.text);
                tb->scroll_steps_saved += step;
                return res;
            }
        }

        if (step < max_steps) {
            if (!tb->host->scroll_wheel || !tb->host->scroll_wheel(tb->host_ctx, anchor_x, anchor_y, wheel_dy)) {
                break;
            }
            if (tb->host->sleep_ms) tb->host->sleep_ms(tb->host_ctx, 40u);
        }
    }
    return res;
}

RosieWatchCalmResult rosie_cu_tool_watch_until_calm(RosieCuToolbelt *tb, RosieCuRect roi,
                                                    uint32_t quiet_frames_needed,
                                                    uint32_t max_frames, uint32_t poll_ms) {
    RosieWatchCalmResult res;
    memset(&res, 0, sizeof(res));
    if (!tb || !tb->host || !tb->host->capture_frame || !tb->tiles) return res;
    if (quiet_frames_needed == 0u) quiet_frames_needed = 4u;
    if (max_frames == 0u) max_frames = 60u;
    if (poll_ms == 0u) poll_ms = 50u;

    uint32_t quiet_streak = 0u;
    bool saw_real_activity = false;
    int32_t min_x = 0x3fffffff, min_y = 0x3fffffff, max_x = -1, max_y = -1;

    for (uint32_t f = 0; f < max_frames; f++) {
        const uint8_t *rgba = NULL;
        int32_t W = 0, H = 0, stride = 0;
        uint64_t ts = 0;
        if (!tb->host->capture_frame(tb->host_ctx, &rgba, &W, &H, &stride, &ts) || !rgba) break;
        if (!ingest_frame_into_tiles(tb->tiles, rgba, W, H, stride, ts)) break;

        res.frames_observed++;
        res.cyclic_ignored += tb->tiles->n_cyclic;

        /* Count non-cyclic, non-media dirty/semantic tiles inside ROI & track changed_roi union */
        uint32_t active_in_roi = 0u;
        int32_t n = tb->tiles->cols * tb->tiles->rows;
        for (int32_t i = 0; i < n; i++) {
            const RosieTileCell *c = &tb->tiles->cells[i];
            if (!c->dirty_this_frame) continue;
            if (c->cls == ROSIE_TILE_CYCLIC_ANIM || c->cls == ROSIE_TILE_MEDIA_STREAM) continue;
            int32_t tx = (i % tb->tiles->cols) * ROSIE_CU_TILE_SIZE;
            int32_t ty = (i / tb->tiles->cols) * ROSIE_CU_TILE_SIZE;
            if (roi.w > 0 && roi.h > 0) {
                if (tx + ROSIE_CU_TILE_SIZE <= roi.x || tx >= roi.x + roi.w ||
                    ty + ROSIE_CU_TILE_SIZE <= roi.y || ty >= roi.y + roi.h) {
                    continue;
                }
            }
            active_in_roi++;
            if (f > 0u) {
                int32_t x2 = tx + ROSIE_CU_TILE_SIZE;
                int32_t y2 = ty + ROSIE_CU_TILE_SIZE;
                if (x2 > W) x2 = W;
                if (y2 > H) y2 = H;
                if (tx < min_x) min_x = tx;
                if (ty < min_y) min_y = ty;
                if (x2 > max_x) max_x = x2;
                if (y2 > max_y) max_y = y2;
            }
        }

        if (active_in_roi > 0u && f > 0u) {
            res.semantic_events++;
            saw_real_activity = true;
            quiet_streak = 0u;
        } else {
            quiet_streak++;
            tb->watch_frames_filtered++;
            if (saw_real_activity && quiet_streak >= quiet_frames_needed) {
                res.settled = true;
                res.elapsed_ms = (f + 1u) * poll_ms;
                if (max_x > min_x && max_y > min_y) {
                    res.changed_roi = (RosieCuRect){ min_x, min_y, max_x - min_x, max_y - min_y };
                }
                return res;
            }
        }

        if (tb->host->sleep_ms) tb->host->sleep_ms(tb->host_ctx, poll_ms);
    }

    if (max_x > min_x && max_y > min_y) {
        res.changed_roi = (RosieCuRect){ min_x, min_y, max_x - min_x, max_y - min_y };
    }
    res.timed_out = !res.settled;
    res.elapsed_ms = res.frames_observed * poll_ms;
    return res;
}

bool rosie_cu_tool_remember(RosieCuToolbelt *tb, const char *key, const char *value,
                            uint32_t step_idx, uint64_t now_us) {
    if (!tb || !tb->mem || !key || !value) return false;
    return rosie_cu_mem_set_reg(tb->mem, key, value, ROSIE_REG_NEEDED_NOW,
                                step_idx, (RosieCuRect){0}, now_us);
}

size_t rosie_cu_tool_recall(const RosieCuToolbelt *tb, char *out, size_t out_cap) {
    if (!tb || !tb->mem || !out || out_cap == 0u) return 0u;
    return rosie_cu_mem_format_needed(tb->mem, out, out_cap);
}

RosieExecOutcome rosie_cu_tool_click_moving(RosieCuToolbelt *tb, uint32_t track_id,
                                            uint64_t state_hash, bool user_confirmed,
                                            uint64_t now_us) {
    RosieExecOutcome out;
    memset(&out, 0, sizeof(out));
    if (!tb || !tb->exec || !tb->mem || !tb->tracker || track_id == 0u) {
        out.status = ROSIE_EXEC_NOOP_FAILED;
        out.reason = "Missing tracker/executor";
        return out;
    }
    RosieCuAction act;
    memset(&act, 0, sizeof(act));
    act.kind             = ROSIE_ACT_CLICK;
    act.pending.track_id = track_id;
    return rosie_cu_exec_dispatch(tb->exec, tb->mem, tb->tiles, tb->tracker,
                                  state_hash, &act, user_confirmed, now_us);
}

size_t rosie_cu_tools_format_manifest(char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    int w = snprintf(out, out_cap,
        "TOOLS:\n"
        "- find_text(query): locate all screen occurrences with quadrant & size\n"
        "- zoom(box_2d): inspect 1:1 native pixels + local OCR\n"
        "- parallax_refine(x,y): two-scale sub-patch consensus & hallucination check\n"
        "- backtrack(exclude_rect): dim searched zone & inspect elsewhere\n"
        "- hover_probe(x,y): hover icon -> read live tooltip via 0.1ms diff & cache\n"
        "- diff_after_action(): return exact changed bounding box after last action\n"
        "- read_a11y(rect): inspect OS accessibility roles, labels & checked state\n"
        "- scroll_until(query,dir): HashME-tracked scroll until target appears\n"
        "- watch_until_calm(roi): cycle-filtered wait (0 LLM calls while spinning)\n"
        "- remember(k,v)/recall() & click_moving(track_id): Bank-2 memory & Chronotope click\n");
    if (w < 0) return 0u;
    return ((size_t)w < out_cap) ? (size_t)w : (out_cap - 1u);
}
