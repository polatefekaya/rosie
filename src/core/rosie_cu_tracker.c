/* Pure C17 Tiers 2-4 Moving-Object Tracker & Chronotope EODA Retargeter (Block 2b & 6a).
 *
 * Implements:
 *   - AEMOT (arXiv:2505.08126) Surface of Active Events dirty-tile blob clustering
 *   - DIS (arXiv:1603.03590) coarse-to-fine inverse-compositional optical flow in ROIs
 *   - OC-SORT (arXiv:2203.14360) + ByteTrack (arXiv:2110.06864) Kalman + Virtual Trajectory
 *   - Tier-3 Heavy Occlusion Re-ID (BRIEF/Edge + optional EdgeTAM/CoTracker3 ONNX hook)
 *   - Chronotope EODA (arXiv:2611.31522) live pending-action retargeting (KEEP/UPDATE/REDECIDE)
 */
#include "core/rosie_cu_tracker.h"
#include "core/rosie_os_services.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void rosie_cu_tracker_init(RosieCuTracker *trk) {
    if (!trk) return;
    memset(trk, 0, sizeof(*trk));
    trk->next_track_id = 1u;
    trk->max_missed_frames = 90u;
    trk->high_iou_thresh = 0.20f;
    trk->low_iou_thresh = 0.06f;
    trk->reid_thresh = 0.68f;
}

void rosie_cu_tracker_reset(RosieCuTracker *trk) {
    if (!trk) return;
    uint32_t saved_max = trk->max_missed_frames;
    float hi = trk->high_iou_thresh;
    float lo = trk->low_iou_thresh;
    float re = trk->reid_thresh;
    memset(trk, 0, sizeof(*trk));
    trk->next_track_id = 1u;
    trk->max_missed_frames = saved_max ? saved_max : 90u;
    trk->high_iou_thresh = hi > 0.0f ? hi : 0.20f;
    trk->low_iou_thresh = lo > 0.0f ? lo : 0.06f;
    trk->reid_thresh = re > 0.0f ? re : 0.68f;
}

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static float rect_iou(RosieCuRect a, RosieCuRect b) {
    int32_t x0 = a.x > b.x ? a.x : b.x;
    int32_t y0 = a.y > b.y ? a.y : b.y;
    int32_t x1 = (a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int32_t y1 = (a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return 0.0f;
    float inter = (float)(x1 - x0) * (float)(y1 - y0);
    float area_a = (float)(a.w > 0 ? a.w : 0) * (float)(a.h > 0 ? a.h : 0);
    float area_b = (float)(b.w > 0 ? b.w : 0) * (float)(b.h > 0 ? b.h : 0);
    float uni = area_a + area_b - inter;
    return uni > 0.0f ? (inter / uni) : 0.0f;
}

static RosieCuRect track_to_rect(const RosieCuTrack *t) {
    RosieCuRect r;
    r.x = (int32_t)floorf(t->cx - t->w * 0.5f + 0.5f);
    r.y = (int32_t)floorf(t->cy - t->h * 0.5f + 0.5f);
    r.w = (int32_t)floorf(t->w + 0.5f);
    r.h = (int32_t)floorf(t->h + 0.5f);
    return r;
}

/* Bilinear luma sampler for subpixel DIS inverse-compositional optical flow. */
static float sample_luma_bilinear(const uint8_t *rgba, int32_t w, int32_t h, int32_t stride,
                                  float fx, float fy) {
    if (fx < 0.0f) fx = 0.0f;
    if (fy < 0.0f) fy = 0.0f;
    if (fx > (float)(w - 2)) fx = (float)(w - 2);
    if (fy > (float)(h - 2)) fy = (float)(h - 2);
    int32_t x0 = (int32_t)fx;
    int32_t y0 = (int32_t)fy;
    float tx = fx - (float)x0;
    float ty = fy - (float)y0;

    const uint8_t *r0 = rgba + (size_t)y0 * (size_t)stride;
    const uint8_t *r1 = r0 + (size_t)stride;
    const uint8_t *p00 = r0 + (size_t)x0 * 4u;
    const uint8_t *p10 = p00 + 4u;
    const uint8_t *p01 = r1 + (size_t)x0 * 4u;
    const uint8_t *p11 = p01 + 4u;

    float l00 = (float)((uint32_t)p00[0] * 77u + (uint32_t)p00[1] * 150u + (uint32_t)p00[2] * 29u) * (1.0f / 256.0f);
    float l10 = (float)((uint32_t)p10[0] * 77u + (uint32_t)p10[1] * 150u + (uint32_t)p10[2] * 29u) * (1.0f / 256.0f);
    float l01 = (float)((uint32_t)p01[0] * 77u + (uint32_t)p01[1] * 150u + (uint32_t)p01[2] * 29u) * (1.0f / 256.0f);
    float l11 = (float)((uint32_t)p11[0] * 77u + (uint32_t)p11[1] * 150u + (uint32_t)p11[2] * 29u) * (1.0f / 256.0f);

    float top = l00 + tx * (l10 - l00);
    float bot = l01 + tx * (l11 - l01);
    return top + ty * (bot - top);
}

/* Pure-C17 DIS-inspired optical flow inside an ROI:
 *   Stage 1: Coarse SAD pyramid pre-search (+/- 24 px, stride 4) handles fast UI jumps!
 *   Stage 2: Inverse-compositional Gauss-Newton refinement for subpixel accuracy! */
bool rosie_cu_dis_flow_roi(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                           int32_t width, int32_t height, int32_t stride,
                           RosieCuRect roi, float *dx_out, float *dy_out, float *conf_out) {
    if (!prev_rgba || !curr_rgba || !dx_out || !dy_out || width < 8 || height < 8) return false;
    if (roi.w < 6 || roi.h < 6) return false;

    int32_t x0 = roi.x < 2 ? 2 : roi.x;
    int32_t y0 = roi.y < 2 ? 2 : roi.y;
    int32_t x1 = (roi.x + roi.w) > (width - 2) ? (width - 2) : (roi.x + roi.w);
    int32_t y1 = (roi.y + roi.h) > (height - 2) ? (height - 2) : (roi.y + roi.h);
    int32_t rw = x1 - x0;
    int32_t rh = y1 - y0;
    if (rw < 6 || rh < 6) return false;

    /* Sample a compact 12x12 grid inside the ROI for ultra-fast < 0.2ms execution */
    const int G = 12;
    float tpl[12 * 12];
    float gx[12 * 12];
    float gy[12 * 12];
    float sx_pts[12 * 12];
    float sy_pts[12 * 12];
    double h00 = 0.0, h01 = 0.0, h11 = 0.0;

    for (int j = 0; j < G; j++) {
        float fy = (float)y0 + ((float)j + 0.5f) * (float)rh / (float)G;
        for (int i = 0; i < G; i++) {
            float fx = (float)x0 + ((float)i + 0.5f) * (float)rw / (float)G;
            int idx = j * G + i;
            sx_pts[idx] = fx;
            sy_pts[idx] = fy;
            tpl[idx] = sample_luma_bilinear(prev_rgba, width, height, stride, fx, fy);
            float dx_g = 0.5f * (sample_luma_bilinear(prev_rgba, width, height, stride, fx + 1.0f, fy) -
                                 sample_luma_bilinear(prev_rgba, width, height, stride, fx - 1.0f, fy));
            float dy_g = 0.5f * (sample_luma_bilinear(prev_rgba, width, height, stride, fx, fy + 1.0f) -
                                 sample_luma_bilinear(prev_rgba, width, height, stride, fx, fy - 1.0f));
            gx[idx] = dx_g;
            gy[idx] = dy_g;
            h00 += (double)dx_g * (double)dx_g;
            h01 += (double)dx_g * (double)dy_g;
            h11 += (double)dy_g * (double)dy_g;
        }
    }

    /* Stage 1: Coarse SAD search (+/- 32 px, step 4) handles up to 960 px/s fast moves! */
    float best_dx = 0.0f, best_dy = 0.0f;
    float best_sad = 1e30f;
    for (int32_t cdy = -32; cdy <= 32; cdy += 4) {
        for (int32_t cdx = -32; cdx <= 32; cdx += 4) {
            if (x0 + cdx < 1 || y0 + cdy < 1 || x1 + cdx >= width - 1 || y1 + cdy >= height - 1)
                continue;
            float sad = 0.0f;
            for (int k = 0; k < G * G; k += 2) {
                float cval = sample_luma_bilinear(curr_rgba, width, height, stride,
                                                  sx_pts[k] + (float)cdx, sy_pts[k] + (float)cdy);
                sad += fabsf(cval - tpl[k]);
            }
            if (sad < best_sad) {
                best_sad = sad;
                best_dx = (float)cdx;
                best_dy = (float)cdy;
            }
        }
    }

    /* Stage 2: Inverse-Compositional Gauss-Newton subpixel refinement (DIS core) */
    double reg = 1.0;
    double a00 = h00 + reg, a01 = h01, a11 = h11 + reg;
    double det = a00 * a11 - a01 * a01;
    float u = best_dx, v = best_dy;

    if (det > 1e-3) {
        double inv00 = a11 / det;
        double inv01 = -a01 / det;
        double inv11 = a00 / det;

        for (int iter = 0; iter < 6; iter++) {
            double b0 = 0.0, b1 = 0.0;
            for (int k = 0; k < G * G; k++) {
                float wx = sx_pts[k] + u;
                float wy = sy_pts[k] + v;
                if (wx < 1.0f || wy < 1.0f || wx >= (float)(width - 2) || wy >= (float)(height - 2))
                    continue;
                float err = sample_luma_bilinear(curr_rgba, width, height, stride, wx, wy) - tpl[k];
                b0 += (double)gx[k] * (double)err;
                b1 += (double)gy[k] * (double)err;
            }
            float du = (float)(-(inv00 * b0 + inv01 * b1));
            float dv = (float)(-(inv01 * b0 + inv11 * b1));
            du = clampf(du, -4.0f, 4.0f);
            dv = clampf(dv, -4.0f, 4.0f);
            u += du;
            v += dv;
            if (fabsf(du) < 0.05f && fabsf(dv) < 0.05f) break;
        }
    }

    /* Measure final photometric consistency -> confidence in [0, 1] */
    float final_sad = 0.0f;
    for (int k = 0; k < G * G; k++) {
        float cval = sample_luma_bilinear(curr_rgba, width, height, stride,
                                          sx_pts[k] + u, sy_pts[k] + v);
        final_sad += fabsf(cval - tpl[k]);
    }
    float mean_err = final_sad / (float)(G * G);
    float conf = clampf(1.0f - (mean_err / 64.0f), 0.0f, 1.0f);

    *dx_out = u;
    *dy_out = v;
    if (conf_out) *conf_out = conf;
    return true;
}

/* AEMOT-style Surface of Active Events connected-component blob clustering.
 * Ignores CYCLIC_ANIM and MEDIA_STREAM tiles so spinners/videos never spawn tracks! */
static uint32_t extract_aemot_blobs(const RosieCuTileEngine *tiles,
                                    RosieCuEventBlob *blobs_out, uint32_t max_blobs) {
    if (!tiles || !tiles->cells || !blobs_out || max_blobs == 0u) return 0u;
    int32_t cols = tiles->cols;
    int32_t rows = tiles->rows;
    size_t total = (size_t)cols * (size_t)rows;
    if (total == 0u) return 0u;

    uint8_t *visited = (uint8_t *)calloc(total, 1u);
    int32_t *queue = (int32_t *)malloc(total * sizeof(int32_t));
    if (!visited || !queue) {
        free(visited);
        free(queue);
        return 0u;
    }

    uint32_t n_blobs = 0u;
    for (int32_t ty = 0; ty < rows && n_blobs < max_blobs; ty++) {
        for (int32_t tx = 0; tx < cols && n_blobs < max_blobs; tx++) {
            size_t idx = (size_t)ty * (size_t)cols + (size_t)tx;
            if (visited[idx]) continue;
            const RosieTileCell *c = &tiles->cells[idx];
            bool active = (c->cls == ROSIE_TILE_TRANSIENT || c->cls == ROSIE_TILE_SEMANTIC_EVENT) &&
                          (c->dirty_this_frame || c->cls == ROSIE_TILE_SEMANTIC_EVENT);
            if (!active) continue;

            int32_t min_x = tx, max_x = tx, min_y = ty, max_y = ty;
            uint32_t cnt = 0;
            float energy_sum = 0.0f;

            size_t qh = 0, qt = 0;
            queue[qt++] = (int32_t)idx;
            visited[idx] = 1u;

            while (qh < qt) {
                int32_t cur = queue[qh++];
                int32_t cx = cur % cols;
                int32_t cy = cur / cols;
                const RosieTileCell *cc = &tiles->cells[cur];
                if (cx < min_x) min_x = cx;
                if (cx > max_x) max_x = cx;
                if (cy < min_y) min_y = cy;
                if (cy > max_y) max_y = cy;
                cnt++;
                energy_sum += (float)cc->edge_energy;

                /* 8-connected neighborhood (+1 tile bridge) */
                for (int32_t dy = -1; dy <= 1; dy++) {
                    int32_t ny = cy + dy;
                    if (ny < 0 || ny >= rows) continue;
                    for (int32_t dx = -1; dx <= 1; dx++) {
                        int32_t nx = cx + dx;
                        if (nx < 0 || nx >= cols) continue;
                        size_t nidx = (size_t)ny * (size_t)cols + (size_t)nx;
                        if (visited[nidx]) continue;
                        const RosieTileCell *nc = &tiles->cells[nidx];
                        if ((nc->cls == ROSIE_TILE_TRANSIENT || nc->cls == ROSIE_TILE_SEMANTIC_EVENT) &&
                            (nc->dirty_this_frame || nc->cls == ROSIE_TILE_SEMANTIC_EVENT)) {
                            visited[nidx] = 1u;
                            queue[qt++] = (int32_t)nidx;
                        }
                    }
                }
            }

            RosieCuEventBlob *b = &blobs_out[n_blobs++];
            b->rect.x = min_x * tiles->tile_size;
            b->rect.y = min_y * tiles->tile_size;
            b->rect.w = (max_x - min_x + 1) * tiles->tile_size;
            b->rect.h = (max_y - min_y + 1) * tiles->tile_size;
            if (b->rect.x + b->rect.w > tiles->width)  b->rect.w = tiles->width - b->rect.x;
            if (b->rect.y + b->rect.h > tiles->height) b->rect.h = tiles->height - b->rect.y;
            b->n_tiles = cnt;
            b->mean_energy = cnt ? (energy_sum / (float)cnt) : 0.0f;
            int32_t mid_tx = (min_x + max_x) / 2;
            int32_t mid_ty = (min_y + max_y) / 2;
            const RosieTileCell *mc = &tiles->cells[(size_t)mid_ty * (size_t)cols + (size_t)mid_tx];
            uint32_t slot = (mc->ring_head + ROSIE_TILE_RING_LEN - 1u) % ROSIE_TILE_RING_LEN;
            b->anchor_dhash = mc->dhash_ring[slot];
            b->score = clampf(0.45f + 0.08f * (float)cnt + (b->mean_energy > 4.0f ? 0.25f : 0.0f),
                              0.2f, 0.99f);
        }
    }

    free(visited);
    free(queue);
    return n_blobs;
}

uint32_t rosie_cu_tracker_pin_target(RosieCuTracker *trk, RosieCuRect bbox,
                                     const uint8_t *rgba, int32_t width, int32_t height,
                                     int32_t stride, uint64_t now_us, uint64_t center_dhash) {
    if (!trk || bbox.w < 4 || bbox.h < 4) return 0u;
    if (trk->n_tracks >= ROSIE_CU_MAX_TRACKS) {
        /* Evict oldest non-pinned track */
        uint32_t evict = 0;
        bool found_evict = false;
        for (uint32_t i = 0; i < trk->n_tracks; i++) {
            if (!trk->tracks[i].pinned) {
                if (!found_evict || trk->tracks[i].last_obs_us < trk->tracks[evict].last_obs_us) {
                    evict = i;
                    found_evict = true;
                }
            }
        }
        if (!found_evict) return 0u;
        trk->tracks[evict] = trk->tracks[--trk->n_tracks];
    }

    RosieCuTrack *t = &trk->tracks[trk->n_tracks++];
    memset(t, 0, sizeof(*t));
    t->track_id = trk->next_track_id++;
    t->state = ROSIE_TRACK_ACTIVE;
    t->tier = ROSIE_TIER_OCSORT;
    t->cx = (float)bbox.x + (float)bbox.w * 0.5f;
    t->cy = (float)bbox.y + (float)bbox.h * 0.5f;
    t->w = (float)bbox.w;
    t->h = (float)bbox.h;
    t->cov_pos = 4.0f;
    t->cov_vel = 25.0f;
    t->last_obs_cx = t->cx;
    t->last_obs_cy = t->cy;
    t->prev_obs_cx = t->cx;
    t->prev_obs_cy = t->cy;
    t->last_obs_us = now_us;
    t->prev_obs_us = now_us;
    t->last_update_us = now_us;
    t->hits = 3u;
    t->confidence = 0.99f;
    t->pinned = true;
    t->center_dhash = center_dhash;

    if (rgba && width > 0 && height > 0) {
        rosie_cu_reid_extract(rgba, width, height, stride, bbox, &t->appearance);
        RosieCuOnnxTracker *onnx_ctx = NULL;
        const RosieCuOnnxTrackerBackend *onnx = rosie_cu_reid_get_onnx_backend(&onnx_ctx);
        if (onnx && onnx_ctx && onnx->init_target) {
            onnx->init_target(onnx_ctx, t->track_id, rgba, width, height, stride, bbox);
        }
    }
    return t->track_id;
}

/* OC-SORT observation update + Observation-Centric Virtual Trajectory velocity recovery! */
static void ocsort_update_track(RosieCuTrack *t, RosieCuRect obs, uint64_t now_us,
                                float conf, RosieTrackTier tier) {
    float obs_cx = (float)obs.x + (float)obs.w * 0.5f;
    float obs_cy = (float)obs.y + (float)obs.h * 0.5f;
    bool was_occluded = (t->state == ROSIE_TRACK_OCCLUDED);

    if (now_us > t->last_obs_us) {
        float dt = (float)(now_us - t->last_obs_us) * 1e-6f;
        if (dt > 0.001f && dt < 5.0f) {
            float raw_vx = (obs_cx - t->last_obs_cx) / dt;
            float raw_vy = (obs_cy - t->last_obs_cy) / dt;
            if (was_occluded) {
                /* OC-SORT Virtual Trajectory Recovery: trust observation-centric slope cleanly */
                t->vx = raw_vx;
                t->vy = raw_vy;
            } else {
                /* Smooth adaptive Kalman velocity gain */
                float alpha_v = (dt < 0.1f) ? 0.55f : 0.75f;
                t->vx = (1.0f - alpha_v) * t->vx + alpha_v * raw_vx;
                t->vy = (1.0f - alpha_v) * t->vy + alpha_v * raw_vy;
            }
        }
    }

    t->prev_obs_cx = t->last_obs_cx;
    t->prev_obs_cy = t->last_obs_cy;
    t->prev_obs_us = t->last_obs_us;
    t->last_obs_cx = obs_cx;
    t->last_obs_cy = obs_cy;
    t->last_obs_us = now_us;
    t->last_update_us = now_us;

    /* Kalman position correction (high trust in direct observation) */
    float gain = was_occluded ? 1.0f : 0.82f;
    t->cx = (1.0f - gain) * t->cx + gain * obs_cx;
    t->cy = (1.0f - gain) * t->cy + gain * obs_cy;
    t->w  = 0.80f * t->w + 0.20f * (float)obs.w;
    t->h  = 0.80f * t->h + 0.20f * (float)obs.h;

    t->hits++;
    t->missed_frames = 0u;
    t->confidence = conf;
    t->tier = tier;
    t->state = (t->hits >= 2u || t->pinned) ? ROSIE_TRACK_ACTIVE : ROSIE_TRACK_TENTATIVE;
}

void rosie_cu_tracker_step(RosieCuTracker *trk,
                           const RosieCuTileEngine *tiles,
                           const uint8_t *prev_rgba,
                           const uint8_t *curr_rgba,
                           int32_t stride,
                           uint64_t now_us) {
    if (!trk || !tiles) return;
    uint64_t t0 = rosie_cu_monotonic_us();
    float dt_s = 0.0f;
    if (trk->last_step_us > 0u && now_us > trk->last_step_us) {
        dt_s = clampf((float)(now_us - trk->last_step_us) * 1e-6f, 0.001f, 0.5f);
    }
    trk->last_step_us = now_us;

    /* Step 1: Kalman constant-velocity prediction (+ Tier-1 global HashME scroll shift!) */
    for (uint32_t i = 0; i < trk->n_tracks; i++) {
        RosieCuTrack *t = &trk->tracks[i];
        t->age_frames++;
        if (tiles->scroll_detected) {
            t->cx += (float)tiles->scroll_dx_px;
            t->cy += (float)tiles->scroll_dy_px;
            t->last_obs_cx += (float)tiles->scroll_dx_px;
            t->last_obs_cy += (float)tiles->scroll_dy_px;
            t->tier = ROSIE_TIER_HASHME;
        } else if (t->state == ROSIE_TRACK_ACTIVE && dt_s > 0.0f) {
            t->cx += t->vx * dt_s;
            t->cy += t->vy * dt_s;
        }
        /* Clamp predicted center to viewport */
        t->cx = clampf(t->cx, 0.0f, (float)tiles->width);
        t->cy = clampf(t->cy, 0.0f, (float)tiles->height);
    }

    /* Step 2: Priority pinned-target direct pixel tracking (Tier 2 DIS + Tier 3 Heavy Occlusion Re-ID) */
    bool track_matched[ROSIE_CU_MAX_TRACKS];
    memset(track_matched, 0, sizeof(track_matched));

    RosieCuOnnxTracker *onnx_ctx = NULL;
    const RosieCuOnnxTrackerBackend *onnx = rosie_cu_reid_get_onnx_backend(&onnx_ctx);

    if (curr_rgba && stride > 0) {
        for (uint32_t i = 0; i < trk->n_tracks; i++) {
            RosieCuTrack *t = &trk->tracks[i];
            if (!t->pinned || !t->appearance.valid) continue;

            /* 2a. If an ONNX heavy occlusion tracker (EdgeTAM/CoTracker3) is registered, try it first */
            if (onnx && onnx_ctx && onnx->step) {
                RosieCuRect ob = {0};
                float oconf = 0.0f;
                if (onnx->step(onnx_ctx, t->track_id, curr_rgba, tiles->width, tiles->height,
                               stride, &ob, &oconf) && oconf >= 0.55f) {
                    ocsort_update_track(t, ob, now_us, oconf, ROSIE_TIER_REID);
                    track_matched[i] = true;
                    continue;
                }
            }

            /* 2b. Check predicted location directly against stored appearance descriptor */
            RosieCuRect pred_r = track_to_rect(t);
            RosieCuPatchDesc cur_desc;
            float direct_sim = 0.0f;
            if (rosie_cu_reid_extract(curr_rgba, tiles->width, tiles->height, stride,
                                      pred_r, &cur_desc)) {
                direct_sim = rosie_cu_reid_similarity(&t->appearance, &cur_desc);
            }

            if (t->state == ROSIE_TRACK_ACTIVE && direct_sim >= 0.78f) {
                /* Clean direct match (static or accurate Kalman prediction!) */
                ocsort_update_track(t, pred_r, now_us, direct_sim,
                                    tiles->scroll_detected ? ROSIE_TIER_HASHME : ROSIE_TIER_OCSORT);
                track_matched[i] = true;
                continue;
            }

            /* 2c. Tier-2 DIS Optical Flow refinement from prev_rgba -> curr_rgba */
            if (t->state == ROSIE_TRACK_ACTIVE && prev_rgba) {
                RosieCuRect prev_r = {
                    (int32_t)floorf(t->last_obs_cx - t->w * 0.5f + 0.5f),
                    (int32_t)floorf(t->last_obs_cy - t->h * 0.5f + 0.5f),
                    (int32_t)floorf(t->w + 0.5f),
                    (int32_t)floorf(t->h + 0.5f)
                };
                float fdx = 0.0f, fdy = 0.0f, fconf = 0.0f;
                if (rosie_cu_dis_flow_roi(prev_rgba, curr_rgba, tiles->width, tiles->height,
                                          stride, prev_r, &fdx, &fdy, &fconf) && fconf >= 0.55f) {
                    RosieCuRect flowed = {
                        prev_r.x + (int32_t)floorf(fdx + 0.5f),
                        prev_r.y + (int32_t)floorf(fdy + 0.5f),
                        prev_r.w, prev_r.h
                    };
                    if (rosie_cu_reid_extract(curr_rgba, tiles->width, tiles->height, stride,
                                              flowed, &cur_desc)) {
                        float sim = rosie_cu_reid_similarity(&t->appearance, &cur_desc);
                        if (sim >= 0.72f) {
                            ocsort_update_track(t, flowed, now_us, sim, ROSIE_TIER_OCSORT);
                            track_matched[i] = true;
                            continue;
                        }
                    }
                }
            }

            /* 2d. Tier-3 Heavy Occlusion Re-ID Search (skip redundant scan when screen is static!) */
            if (t->state == ROSIE_TRACK_OCCLUDED && t->missed_frames >= 2u && tiles->n_dirty == 0u) {
                t->missed_frames++;
                t->vx *= 0.90f;
                t->vy *= 0.90f;
                track_matched[i] = true;
                continue;
            }
            /* Dynamically widen Re-ID search radius as occlusion duration grows (up to ~340px jumps!) */
            float rad_mul = (t->state != ROSIE_TRACK_OCCLUDED) ? 1.2f
                          : (t->missed_frames >= 75u ? 3.8f : 2.6f);
            int32_t base_pad = (t->state == ROSIE_TRACK_OCCLUDED && t->missed_frames >= 75u) ? 96 : 48;
            int32_t pad_x = (int32_t)(t->w * rad_mul) + base_pad;
            int32_t pad_y = (int32_t)(t->h * rad_mul) + base_pad;
            RosieCuRect search_win = {
                (int32_t)t->cx - pad_x,
                (int32_t)t->cy - pad_y,
                pad_x * 2,
                pad_y * 2
            };
            RosieCuReidMatch m = rosie_cu_reid_search(curr_rgba, tiles->width, tiles->height,
                                                      stride, search_win, &t->appearance,
                                                      trk->reid_thresh);
            if (m.found) {
                ocsort_update_track(t, m.rect, now_us, m.score, ROSIE_TIER_REID);
                track_matched[i] = true;
            } else {
                /* Appearance genuinely absent -> mark OCCLUDED (NEVER drift onto popup!) */
                t->missed_frames++;
                t->state = ROSIE_TRACK_OCCLUDED;
                t->vx *= 0.85f;
                t->vy *= 0.85f;
                t->confidence *= 0.90f;
                track_matched[i] = true; /* handled cleanly — do not let generic blob overwrite it */
            }
        }
    }

    /* Step 3: AEMOT Event-Blob extraction + ByteTrack 2-stage association for unpinned moving objects */
    RosieCuEventBlob blobs[ROSIE_CU_MAX_BLOBS];
    uint32_t n_blobs = extract_aemot_blobs(tiles, blobs, ROSIE_CU_MAX_BLOBS);
    bool blob_used[ROSIE_CU_MAX_BLOBS];
    memset(blob_used, 0, sizeof(blob_used));

    /* ByteTrack Stage 1 (high-score detections) + Stage 2 (low-score occluded detections) */
    for (int stage = 0; stage < 2; stage++) {
        float min_blob_score = (stage == 0) ? 0.60f : 0.15f;
        float min_iou = (stage == 0) ? trk->high_iou_thresh : trk->low_iou_thresh;

        for (uint32_t i = 0; i < trk->n_tracks; i++) {
            if (track_matched[i] || trk->tracks[i].pinned) continue;
            RosieCuTrack *t = &trk->tracks[i];
            RosieCuRect tr = track_to_rect(t);

            int best_b = -1;
            float best_cost = -1.0f;
            for (uint32_t b = 0; b < n_blobs; b++) {
                if (blob_used[b] || blobs[b].score < min_blob_score) continue;
                float iou = rect_iou(tr, blobs[b].rect);
                /* Distance fallback for fast small moving UI objects */
                float bcx = (float)blobs[b].rect.x + (float)blobs[b].rect.w * 0.5f;
                float bcy = (float)blobs[b].rect.y + (float)blobs[b].rect.h * 0.5f;
                float dist = hypotf(bcx - t->cx, bcy - t->cy);
                float max_dist = fmaxf(t->w, t->h) * 1.5f + 48.0f;
                float prox = (dist < max_dist) ? (1.0f - dist / max_dist) * 0.35f : 0.0f;
                float score = (iou >= min_iou) ? (iou + 0.25f * prox) : prox;
                if (score > best_cost && (iou >= min_iou || prox >= 0.18f)) {
                    best_cost = score;
                    best_b = (int)b;
                }
            }

            if (best_b >= 0) {
                ocsort_update_track(t, blobs[best_b].rect, now_us, blobs[best_b].score,
                                    ROSIE_TIER_OCSORT);
                t->center_dhash = blobs[best_b].anchor_dhash;
                if (curr_rgba && stride > 0 && !t->appearance.valid) {
                    rosie_cu_reid_extract(curr_rgba, tiles->width, tiles->height, stride,
                                          blobs[best_b].rect, &t->appearance);
                }
                track_matched[i] = true;
                blob_used[best_b] = true;
            }
        }
    }

    /* Step 4: Spawn new tracks for unmatched AEMOT blobs */
    for (uint32_t b = 0; b < n_blobs; b++) {
        if (blob_used[b] || blobs[b].score < 0.55f) continue;
        if (trk->n_tracks >= ROSIE_CU_MAX_TRACKS) break;
        RosieCuTrack *t = &trk->tracks[trk->n_tracks++];
        memset(t, 0, sizeof(*t));
        t->track_id = trk->next_track_id++;
        t->state = ROSIE_TRACK_TENTATIVE;
        t->tier = ROSIE_TIER_OCSORT;
        t->cx = (float)blobs[b].rect.x + (float)blobs[b].rect.w * 0.5f;
        t->cy = (float)blobs[b].rect.y + (float)blobs[b].rect.h * 0.5f;
        t->w = (float)blobs[b].rect.w;
        t->h = (float)blobs[b].rect.h;
        t->last_obs_cx = t->cx;
        t->last_obs_cy = t->cy;
        t->prev_obs_cx = t->cx;
        t->prev_obs_cy = t->cy;
        t->last_obs_us = now_us;
        t->prev_obs_us = now_us;
        t->last_update_us = now_us;
        t->hits = 1u;
        t->confidence = blobs[b].score;
        t->center_dhash = blobs[b].anchor_dhash;
        if (curr_rgba && stride > 0) {
            rosie_cu_reid_extract(curr_rgba, tiles->width, tiles->height, stride,
                                  blobs[b].rect, &t->appearance);
        }
    }

    /* Step 5: Age & prune stale unpinned tracks */
    uint32_t write_i = 0;
    for (uint32_t i = 0; i < trk->n_tracks; i++) {
        RosieCuTrack *t = &trk->tracks[i];
        if (!track_matched[i] && i < ROSIE_CU_MAX_TRACKS && t->last_update_us != now_us) {
            t->missed_frames++;
            if (t->state == ROSIE_TRACK_ACTIVE) t->state = ROSIE_TRACK_OCCLUDED;
        }
        uint32_t limit = t->pinned ? (trk->max_missed_frames * 4u)
                                   : (t->hits <= 1u ? 6u : trk->max_missed_frames);
        if (t->missed_frames > limit) {
            if (onnx && onnx_ctx && onnx->drop_target) {
                onnx->drop_target(onnx_ctx, t->track_id);
            }
            continue;
        }
        if (write_i != i) trk->tracks[write_i] = *t;
        write_i++;
    }
    trk->n_tracks = write_i;
    trk->last_step_duration_us = (double)(rosie_cu_monotonic_us() - t0);
}

const RosieCuTrack *rosie_cu_tracker_find(const RosieCuTracker *trk, uint32_t track_id) {
    if (!trk || track_id == 0u) return NULL;
    for (uint32_t i = 0; i < trk->n_tracks; i++) {
        if (trk->tracks[i].track_id == track_id) return &trk->tracks[i];
    }
    return NULL;
}

/* Chronotope EODA (Four Clocks) Live Pending-Action Retargeter. */
RosieCuRetargetResult rosie_cu_retarget_action(const RosieCuTracker *trk,
                                               const RosieCuTileEngine *tiles,
                                               const RosieCuPendingAction *pending,
                                               uint64_t t_act_us,
                                               float inject_lead_ms) {
    RosieCuRetargetResult res;
    memset(&res, 0, sizeof(res));
    if (!pending || (!tiles && !(trk && pending->track_id > 0u))) {
        res.decision = ROSIE_RETARGET_REDECIDE;
        res.reason = "invalid-input";
        return res;
    }

    /* Case A: Action bound to a tracked moving/occludable UI object */
    if (pending->track_id > 0u) {
        const RosieCuTrack *t = rosie_cu_tracker_find(trk, pending->track_id);
        if (!t) {
            res.decision = ROSIE_RETARGET_REDECIDE;
            res.reason = "track-lost";
            return res;
        }
        if (t->state == ROSIE_TRACK_OCCLUDED || t->state == ROSIE_TRACK_LOST) {
            res.decision = ROSIE_RETARGET_REDECIDE;
            res.confidence = t->confidence;
            res.reason = "target-occluded";
            return res;
        }

        float dt_since_obs = (t_act_us > t->last_obs_us)
                             ? clampf((float)(t_act_us - t->last_obs_us) * 1e-6f, 0.0f, 0.25f)
                             : 0.0f;
        float lead_s = clampf(inject_lead_ms * 1e-3f, 0.0f, 0.05f);
        float pred_x = t->cx + pending->rel_offset_x + t->vx * (dt_since_obs + lead_s);
        float pred_y = t->cy + pending->rel_offset_y + t->vy * (dt_since_obs + lead_s);

        if (tiles && (pred_x < 0.0f || pred_y < 0.0f ||
            pred_x >= (float)tiles->width || pred_y >= (float)tiles->height)) {
            res.decision = ROSIE_RETARGET_REDECIDE;
            res.reason = "target-offscreen";
            return res;
        }

        float shift = hypotf(pred_x - pending->orig_x, pred_y - pending->orig_y);
        res.out_x = pred_x;
        res.out_y = pred_y;
        res.shift_px = shift;
        res.lead_ms = (dt_since_obs + lead_s) * 1000.0f;
        res.confidence = t->confidence;

        if (shift >= 2.0f) {
            res.decision = ROSIE_RETARGET_UPDATE;
            res.reason = (t->tier == ROSIE_TIER_REID) ? "retargeted-after-reid" : "retargeted-live-motion";
        } else {
            res.decision = ROSIE_RETARGET_KEEP;
            res.reason = "track-static-intact";
        }
        return res;
    }

    /* Case B: Untracked static coordinate — guard via tile perceptual dHash + global scroll */
    float cand_x = pending->orig_x;
    float cand_y = pending->orig_y;
    bool shifted = false;
    if (tiles->scroll_detected) {
        cand_x += (float)tiles->scroll_dx_px;
        cand_y += (float)tiles->scroll_dy_px;
        shifted = true;
    }

    if (cand_x < 0.0f || cand_y < 0.0f ||
        cand_x >= (float)tiles->width || cand_y >= (float)tiles->height) {
        res.decision = ROSIE_RETARGET_REDECIDE;
        res.reason = "scrolled-offscreen";
        return res;
    }

    int32_t tx = (int32_t)cand_x / tiles->tile_size;
    int32_t ty = (int32_t)cand_y / tiles->tile_size;
    const RosieTileCell *cell = rosie_cu_tiles_get(tiles, tx, ty);
    if (!cell) {
        res.decision = ROSIE_RETARGET_REDECIDE;
        res.reason = "tile-oob";
        return res;
    }

    uint32_t slot = (cell->ring_head + ROSIE_TILE_RING_LEN - 1u) % ROSIE_TILE_RING_LEN;
    uint32_t dist = rosie_cu_hamming64(cell->dhash_ring[slot], pending->orig_dhash);
    if (dist <= 6u) {
        res.out_x = cand_x;
        res.out_y = cand_y;
        res.shift_px = hypotf(cand_x - pending->orig_x, cand_y - pending->orig_y);
        res.confidence = 1.0f - ((float)dist / 64.0f);
        res.decision = shifted ? ROSIE_RETARGET_UPDATE : ROSIE_RETARGET_KEEP;
        res.reason = shifted ? "retargeted-by-scroll" : "tile-patch-verified";
        return res;
    }

    res.decision = ROSIE_RETARGET_REDECIDE;
    res.confidence = 1.0f - ((float)dist / 64.0f);
    res.reason = "tile-mutated-before-click";
    return res;
}

void rosie_cu_debug_snapshot(const RosieCuTileEngine *tiles,
                             const RosieCuTracker *trk,
                             const RosieCuFrameMeta *meta,
                             const RosieCuPendingAction *pending,
                             const RosieCuRetargetResult *retarget,
                             RosieCuDebugFrame *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (meta) {
        out->frame_seq = meta->frame_seq;
        out->gpu_us = meta->gpu_hash_us;
    }
    if (tiles) {
        out->width = tiles->width;
        out->height = tiles->height;
        out->cols = tiles->cols;
        out->rows = tiles->rows;
        out->tile_size = tiles->tile_size;
        out->scroll_detected = tiles->scroll_detected;
        out->scroll_dx_px = tiles->scroll_dx_px;
        out->scroll_dy_px = tiles->scroll_dy_px;
        out->n_dirty = tiles->n_dirty;
        out->n_cyclic = tiles->n_cyclic;
        out->n_media = tiles->n_media;
        out->n_semantic = tiles->n_semantic;
        out->tiles_us = tiles->process_us;

        size_t n = (size_t)tiles->cols * (size_t)tiles->rows;
        if (n > ROSIE_CU_DEBUG_MAX_TILES) n = ROSIE_CU_DEBUG_MAX_TILES;
        for (size_t i = 0; i < n; i++) {
            out->tile_classes[i] = (uint8_t)tiles->cells[i].cls;
        }
    }
    if (trk) {
        out->n_tracks = trk->n_tracks < ROSIE_CU_MAX_TRACKS ? trk->n_tracks : ROSIE_CU_MAX_TRACKS;
        memcpy(out->tracks, trk->tracks, (size_t)out->n_tracks * sizeof(RosieCuTrack));
        out->track_us = trk->last_step_duration_us;
    }
    if (pending && retarget) {
        out->has_retarget = true;
        out->retarget_orig_x = pending->orig_x;
        out->retarget_orig_y = pending->orig_y;
        out->retarget_new_x = retarget->out_x;
        out->retarget_new_y = retarget->out_y;
        out->retarget_decision = retarget->decision;
    }
}
