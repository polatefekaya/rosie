/* Pure C17 Tier-1 Screen-Content Tile Engine Implementation (Block 2a).
 *
 * ZERO GLib / GTK / Wayland / Win32 UI headers.
 */
#include "core/rosie_cu_tiles.h"
#include "core/rosie_os_services.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

uint64_t rosie_cu_monotonic_us(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq = {0};
    LARGE_INTEGER now;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)((now.QuadPart * 1000000ULL) / (uint64_t)freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000L);
#endif
}

uint32_t rosie_cu_hamming64(uint64_t a, uint64_t b) {
    uint64_t x = a ^ b;
#if defined(__GNUC__) || defined(__clang__)
    return (uint32_t)__builtin_popcountll(x);
#else
    x -= (x >> 1) & 0x5555555555555555ULL;
    x = (x & 0x3333333333333333ULL) + ((x >> 2) & 0x3333333333333333ULL);
    x = (x + (x >> 4)) & 0x0F0F0F0F0F0F0F0FULL;
    return (uint32_t)((x * 0x0101010101010101ULL) >> 56);
#endif
}

const char *rosie_tile_class_name(RosieTileClass cls) {
    switch (cls) {
        case ROSIE_TILE_STATIC:         return "STATIC";
        case ROSIE_TILE_TRANSIENT:      return "TRANSIENT";
        case ROSIE_TILE_CYCLIC_ANIM:    return "CYCLIC_ANIM";
        case ROSIE_TILE_MEDIA_STREAM:   return "MEDIA_STREAM";
        case ROSIE_TILE_TEXT_STREAM:    return "TEXT_STREAM";
        case ROSIE_TILE_SCROLL_SHIFT:   return "SCROLL_SHIFT";
        case ROSIE_TILE_SEMANTIC_EVENT: return "SEMANTIC_EVENT";
        default:                        return "UNKNOWN";
    }
}

static uint32_t next_pow2_u32(uint32_t v) {
    if (v < 64u) return 64u;
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    return v + 1u;
}

bool rosie_cu_tiles_init(RosieCuTileEngine *eng, int32_t width, int32_t height) {
    if (!eng || width <= 0 || height <= 0) return false;
    memset(eng, 0, sizeof(*eng));
    eng->width = width;
    eng->height = height;
    eng->tile_size = ROSIE_CU_TILE_SIZE;
    eng->cols = (width + eng->tile_size - 1) / eng->tile_size;
    eng->rows = (height + eng->tile_size - 1) / eng->tile_size;

    size_t n = (size_t)eng->cols * (size_t)eng->rows;
    eng->cells = (RosieTileCell *)calloc(n, sizeof(RosieTileCell));
    if (!eng->cells) return false;

    uint32_t tbl_cap = next_pow2_u32((uint32_t)(n * 4u));
    eng->hashme_tbl = (RosieHashMeSlot *)calloc(tbl_cap, sizeof(RosieHashMeSlot));
    if (!eng->hashme_tbl) {
        free(eng->cells);
        eng->cells = NULL;
        return false;
    }
    eng->hashme_mask = tbl_cap - 1u;
    eng->hashme_stamp = 1u;

    eng->settle_ms = 260u;
    eng->media_ms = 1400u;
    eng->dhash_near_bits = 3u;
    return true;
}

void rosie_cu_tiles_free(RosieCuTileEngine *eng) {
    if (!eng) return;
    free(eng->cells);
    free(eng->hashme_tbl);
    memset(eng, 0, sizeof(*eng));
}

void rosie_cu_tiles_reset(RosieCuTileEngine *eng) {
    if (!eng || !eng->cells) return;
    size_t n = (size_t)eng->cols * (size_t)eng->rows;
    memset(eng->cells, 0, n * sizeof(RosieTileCell));
    eng->frame_count = 0;
    eng->hashme_stamp++;
    if (eng->hashme_stamp == 0u) {
        memset(eng->hashme_tbl, 0, ((size_t)eng->hashme_mask + 1u) * sizeof(RosieHashMeSlot));
        eng->hashme_stamp = 1u;
    }
    eng->scroll_detected = false;
    eng->scroll_dx_tiles = 0;
    eng->scroll_dy_tiles = 0;
    eng->scroll_dx_px = 0;
    eng->scroll_dy_px = 0;
    eng->scroll_confidence = 0.0f;
    eng->pano_origin_tx = 0;
    eng->pano_origin_ty = 0;
    eng->pano_head = 0;
    eng->pano_count = 0;
    memset(eng->pano_ring, 0, sizeof(eng->pano_ring));
}

static inline uint32_t rgb_luma(uint8_t r, uint8_t g, uint8_t b) {
    return ((uint32_t)r * 77u + (uint32_t)g * 150u + (uint32_t)b * 29u) >> 8;
}

/* Pure-C17 tile hasher matching `shaders/cu_tile_hash.comp`. */
static void hash_one_tile_rgba(const uint8_t *rgba, int32_t width, int32_t height,
                               int32_t stride, int32_t tx, int32_t ty,
                               RosieCuTileHash *out) {
    const int32_t ts = ROSIE_CU_TILE_SIZE;
    const int32_t x0 = tx * ts;
    const int32_t y0 = ty * ts;
    const int32_t x1 = (x0 + ts < width) ? (x0 + ts) : width;
    const int32_t y1 = (y0 + ts < height) ? (y0 + ts) : height;
    const int32_t tw = x1 - x0;
    const int32_t th = y1 - y0;

    if (tw <= 0 || th <= 0) {
        memset(out, 0, sizeof(*out));
        return;
    }

    uint64_t fnv = 14695981039346656037ULL;
    uint32_t luma_sum = 0;
    uint32_t edge_sum = 0;
    uint32_t r_sum = 0, g_sum = 0, b_sum = 0;
    uint32_t pix_cnt = 0;

    /* 9x8 downsampled luminance grid for 64-bit horizontal gradient dHash */
    uint32_t grid_sum[8][9];
    uint32_t grid_cnt[8][9];
    memset(grid_sum, 0, sizeof(grid_sum));
    memset(grid_cnt, 0, sizeof(grid_cnt));

    for (int32_t py = 0; py < th; py++) {
        const uint8_t *row = rgba + (size_t)(y0 + py) * (size_t)stride + (size_t)x0 * 4u;
        int32_t gy = (py * 8) / th;
        if (gy > 7) gy = 7;
        uint32_t prev_l = 0;
        for (int32_t px = 0; px < tw; px++) {
            uint8_t r = row[px * 4 + 0];
            uint8_t g = row[px * 4 + 1];
            uint8_t b = row[px * 4 + 2];
            uint32_t packed = (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16);
            fnv ^= (uint64_t)packed;
            fnv *= 1099511628211ULL;

            uint32_t l = rgb_luma(r, g, b);
            luma_sum += l;
            r_sum += r;
            g_sum += g;
            b_sum += b;
            if (px > 0) {
                int32_t diff = (int32_t)l - (int32_t)prev_l;
                edge_sum += (uint32_t)(diff < 0 ? -diff : diff);
            }
            prev_l = l;

            int32_t gx = (px * 9) / tw;
            if (gx > 8) gx = 8;
            grid_sum[gy][gx] += l;
            grid_cnt[gy][gx] += 1u;
            pix_cnt++;
        }
    }

    uint64_t dhash = 0;
    int bit = 0;
    for (int gy = 0; gy < 8; gy++) {
        for (int gx = 0; gx < 8; gx++) {
            uint32_t l0 = grid_cnt[gy][gx]     ? (grid_sum[gy][gx]     / grid_cnt[gy][gx])     : 0u;
            uint32_t l1 = grid_cnt[gy][gx + 1] ? (grid_sum[gy][gx + 1] / grid_cnt[gy][gx + 1]) : 0u;
            if (l1 > l0) dhash |= (1ULL << bit);
            bit++;
        }
    }

    uint32_t mean_r = pix_cnt ? (r_sum / pix_cnt) : 0u;
    uint32_t mean_g = pix_cnt ? (g_sum / pix_cnt) : 0u;
    uint32_t mean_b = pix_cnt ? (b_sum / pix_cnt) : 0u;

    out->exact_hash = fnv;
    out->dhash = dhash;
    out->edge_energy = pix_cnt ? (edge_sum / pix_cnt) : 0u;
    out->luma_mean = pix_cnt ? (luma_sum / pix_cnt) : 0u;
    out->dominant_rgba = (mean_r & 0xFFu) | ((mean_g & 0xFFu) << 8) |
                         ((mean_b & 0xFFu) << 16) | (0xFFu << 24);
    out->dirty_flag = 1u;
}

void rosie_cu_tiles_hash_rgba(const uint8_t *rgba, int32_t width, int32_t height, int32_t stride,
                              const RosieCuRect *damage, uint32_t n_damage,
                              RosieCuTileHash *tiles_out, size_t max_tiles) {
    if (!rgba || !tiles_out || width <= 0 || height <= 0) return;
    const int32_t ts = ROSIE_CU_TILE_SIZE;
    const int32_t cols = (width + ts - 1) / ts;
    const int32_t rows = (height + ts - 1) / ts;
    if ((size_t)cols * (size_t)rows > max_tiles) return;

    if (!damage || n_damage == 0u) {
        for (int32_t ty = 0; ty < rows; ty++) {
            for (int32_t tx = 0; tx < cols; tx++) {
                hash_one_tile_rgba(rgba, width, height, stride, tx, ty,
                                   &tiles_out[(size_t)ty * (size_t)cols + (size_t)tx]);
            }
        }
        return;
    }

    for (size_t i = 0; i < (size_t)cols * (size_t)rows; i++) {
        tiles_out[i].dirty_flag = 0u;
    }
    for (uint32_t d = 0; d < n_damage; d++) {
        int32_t tx0 = damage[d].x / ts;
        int32_t ty0 = damage[d].y / ts;
        int32_t tx1 = (damage[d].x + damage[d].w + ts - 1) / ts;
        int32_t ty1 = (damage[d].y + damage[d].h + ts - 1) / ts;
        if (tx0 < 0) tx0 = 0;
        if (ty0 < 0) ty0 = 0;
        if (tx1 > cols) tx1 = cols;
        if (ty1 > rows) ty1 = rows;
        for (int32_t ty = ty0; ty < ty1; ty++) {
            for (int32_t tx = tx0; tx < tx1; tx++) {
                size_t idx = (size_t)ty * (size_t)cols + (size_t)tx;
                if (tiles_out[idx].dirty_flag == 0u) {
                    hash_one_tile_rgba(rgba, width, height, stride, tx, ty, &tiles_out[idx]);
                }
            }
        }
    }
}

/* HashME open-addressed table helpers (O(1) insert & lookup with stamp-based O(1) clear). */
static inline uint64_t mix64(uint64_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdULL;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ULL;
    k ^= k >> 33;
    return k;
}

static void hashme_insert(RosieCuTileEngine *eng, uint64_t key, int16_t tx, int16_t ty) {
    if (key == 0ULL) return;
    uint32_t idx = (uint32_t)mix64(key) & eng->hashme_mask;
    for (uint32_t probe = 0; probe < 12u; probe++) {
        RosieHashMeSlot *s = &eng->hashme_tbl[idx];
        if (s->stamp != eng->hashme_stamp) {
            s->key_hash = key;
            s->tx = tx;
            s->ty = ty;
            s->stamp = eng->hashme_stamp;
            return;
        }
        /* Repeated UI tiles (borders, indent spaces, repeated icons) produce ambiguous vectors:
         * mark them ambiguous (tx = -32768) so only unique landmarks vote for (dx, dy)! */
        if (s->key_hash == key) {
            s->tx = -32768;
            s->ty = -32768;
            return;
        }
        idx = (idx + 1u) & eng->hashme_mask;
    }
}

static bool hashme_lookup(const RosieCuTileEngine *eng, uint64_t key, int16_t *out_tx, int16_t *out_ty) {
    if (key == 0ULL) return false;
    uint32_t idx = (uint32_t)mix64(key) & eng->hashme_mask;
    for (uint32_t probe = 0; probe < 12u; probe++) {
        const RosieHashMeSlot *s = &eng->hashme_tbl[idx];
        if (s->stamp != eng->hashme_stamp) return false;
        if (s->key_hash == key) {
            if (s->tx == -32768) return false; /* ambiguous repeated tile */
            *out_tx = s->tx;
            *out_ty = s->ty;
            return true;
        }
        idx = (idx + 1u) & eng->hashme_mask;
    }
    return false;
}

static void pano_push(RosieCuTileEngine *eng, int32_t tx, int32_t virt_ty,
                      const RosieTileCell *cell, uint64_t now_us) {
    RosiePanoTile *pt = &eng->pano_ring[eng->pano_head];
    pt->tx = tx;
    pt->virt_ty = virt_ty;
    pt->exact_hash = cell->last_static_exact;
    pt->dhash = cell->last_static_dhash;
    pt->dominant_rgba = cell->dominant_rgba;
    pt->captured_us = now_us;
    pt->valid = true;
    eng->pano_head = (eng->pano_head + 1u) % ROSIE_TILE_PANO_SLOTS;
    if (eng->pano_count < ROSIE_TILE_PANO_SLOTS) eng->pano_count++;
}

typedef struct {
    int16_t  dx;
    int16_t  dy;
    uint32_t votes;
} DispVote;

void rosie_cu_tiles_update(RosieCuTileEngine *eng,
                           const RosieCuFrameMeta *meta,
                           const RosieCuTileHash *tiles,
                           size_t n_tiles) {
    if (!eng || !eng->cells || !tiles) return;
    uint64_t t_start = rosie_cu_monotonic_us();
    uint64_t now_us = (meta && meta->timestamp_us > 0) ? meta->timestamp_us : t_start;

    size_t total = (size_t)eng->cols * (size_t)eng->rows;
    if (n_tiles < total) total = n_tiles;

    eng->scroll_detected = false;
    eng->scroll_dx_tiles = 0;
    eng->scroll_dy_tiles = 0;
    eng->scroll_dx_px = 0;
    eng->scroll_dy_px = 0;
    eng->scroll_confidence = 0.0f;

    eng->n_dirty = 0;
    eng->n_static = 0;
    eng->n_cyclic = 0;
    eng->n_media = 0;
    eng->n_text_stream = 0;
    eng->n_scroll = 0;
    eng->n_semantic = 0;

    /* First frame: seed all tiles as settled STATIC anchors & populate HashME table. */
    if (eng->frame_count == 0u) {
        for (int32_t ty = 0; ty < eng->rows; ty++) {
            for (int32_t tx = 0; tx < eng->cols; tx++) {
                size_t idx = (size_t)ty * (size_t)eng->cols + (size_t)tx;
                if (idx >= total) continue;
                RosieTileCell *c = &eng->cells[idx];
                const RosieCuTileHash *t = &tiles[idx];
                c->exact_ring[0] = t->exact_hash;
                c->dhash_ring[0] = t->dhash;
                c->time_ring_us[0] = now_us;
                c->ring_head = 1u;
                c->ring_count = 1u;
                c->last_static_exact = t->exact_hash;
                c->last_static_dhash = t->dhash;
                c->last_change_us = now_us;
                c->dominant_rgba = t->dominant_rgba;
                c->edge_energy = t->edge_energy;
                c->luma_mean = t->luma_mean;
                c->cls = ROSIE_TILE_STATIC;
                c->has_settled_anchor = true;
                c->dirty_this_frame = false;
                eng->n_static++;
                if (t->edge_energy >= 3u) {
                    hashme_insert(eng, t->exact_hash, (int16_t)tx, (int16_t)ty);
                }
            }
        }
        eng->frame_count = 1u;
        eng->process_us = (double)(rosie_cu_monotonic_us() - t_start);
        return;
    }

    /* Phase A: IEEE Screen-Content HashME / IntraBC global scroll/teleport consensus voting. */
    DispVote votes[64];
    uint32_t n_votes = 0;
    uint32_t textured_changed = 0;

    if (meta && meta->has_hw_move && (meta->hw_move_dx != 0 || meta->hw_move_dy != 0)) {
        eng->scroll_detected = true;
        eng->scroll_dx_px = meta->hw_move_dx;
        eng->scroll_dy_px = meta->hw_move_dy;
        eng->scroll_dx_tiles = meta->hw_move_dx / eng->tile_size;
        eng->scroll_dy_tiles = meta->hw_move_dy / eng->tile_size;
        eng->scroll_confidence = 1.0f;
    } else {
        for (int32_t ty = 0; ty < eng->rows; ty++) {
            for (int32_t tx = 0; tx < eng->cols; tx++) {
                size_t idx = (size_t)ty * (size_t)eng->cols + (size_t)tx;
                if (idx >= total) continue;
                const RosieCuTileHash *t = &tiles[idx];
                const RosieTileCell *c = &eng->cells[idx];
                uint32_t prev_slot = (c->ring_head + ROSIE_TILE_RING_LEN - 1u) % ROSIE_TILE_RING_LEN;
                bool changed = (t->dirty_flag != 0u) && (t->exact_hash != c->exact_ring[prev_slot]);
                if (!changed || t->edge_energy < 3u) continue;
                textured_changed++;

                int16_t prev_tx = 0, prev_ty = 0;
                if (hashme_lookup(eng, t->exact_hash, &prev_tx, &prev_ty)) {
                    int16_t dx = (int16_t)(tx - prev_tx);
                    int16_t dy = (int16_t)(ty - prev_ty);
                    if (dx == 0 && dy == 0) continue;
                    bool merged = false;
                    for (uint32_t v = 0; v < n_votes; v++) {
                        if (votes[v].dx == dx && votes[v].dy == dy) {
                            votes[v].votes++;
                            merged = true;
                            break;
                        }
                    }
                    if (!merged && n_votes < 64u) {
                        votes[n_votes].dx = dx;
                        votes[n_votes].dy = dy;
                        votes[n_votes].votes = 1u;
                        n_votes++;
                    }
                }
            }
        }

        uint32_t best_votes = 0;
        int16_t best_dx = 0, best_dy = 0;
        for (uint32_t v = 0; v < n_votes; v++) {
            if (votes[v].votes > best_votes) {
                best_votes = votes[v].votes;
                best_dx = votes[v].dx;
                best_dy = votes[v].dy;
            }
        }

        if (textured_changed >= 6u && best_votes >= 4u) {
            float conf = (float)best_votes / (float)textured_changed;
            if (conf >= 0.42f) {
                eng->scroll_detected = true;
                eng->scroll_dx_tiles = best_dx;
                eng->scroll_dy_tiles = best_dy;
                eng->scroll_dx_px = best_dx * eng->tile_size;
                eng->scroll_dy_px = best_dy * eng->tile_size;
                eng->scroll_confidence = conf;

                /* Archive scrolled-off edge band into Panoramic Virtual Canvas */
                eng->pano_origin_tx -= best_dx;
                eng->pano_origin_ty -= best_dy;
                if (best_dy < 0) {
                    /* Content moved UP (user scrolled down): top rows scrolled off */
                    int32_t band = -best_dy;
                    if (band > eng->rows) band = eng->rows;
                    for (int32_t ry = 0; ry < band; ry++) {
                        for (int32_t rx = 0; rx < eng->cols; rx += 4) {
                            const RosieTileCell *sc = &eng->cells[(size_t)ry * (size_t)eng->cols + (size_t)rx];
                            if (sc->edge_energy >= 3u) {
                                pano_push(eng, rx, eng->pano_origin_ty + ry, sc, now_us);
                            }
                        }
                    }
                } else if (best_dy > 0) {
                    int32_t band = best_dy;
                    if (band > eng->rows) band = eng->rows;
                    for (int32_t ry = eng->rows - band; ry < eng->rows; ry++) {
                        for (int32_t rx = 0; rx < eng->cols; rx += 4) {
                            const RosieTileCell *sc = &eng->cells[(size_t)ry * (size_t)eng->cols + (size_t)rx];
                            if (sc->edge_energy >= 3u) {
                                pano_push(eng, rx, eng->pano_origin_ty + ry, sc, now_us);
                            }
                        }
                    }
                }
            }
        }
    }

    /* Phase B: Per-tile 32-frame temporal cycle / media / scroll / semantic classifier. */
    const uint64_t settle_us = (uint64_t)eng->settle_ms * 1000ULL;
    const uint64_t media_us  = (uint64_t)eng->media_ms * 1000ULL;

    for (int32_t ty = 0; ty < eng->rows; ty++) {
        for (int32_t tx = 0; tx < eng->cols; tx++) {
            size_t idx = (size_t)ty * (size_t)eng->cols + (size_t)tx;
            if (idx >= total) continue;
            RosieTileCell *c = &eng->cells[idx];
            const RosieCuTileHash *t = &tiles[idx];

            uint32_t prev_slot = (c->ring_head + ROSIE_TILE_RING_LEN - 1u) % ROSIE_TILE_RING_LEN;
            uint64_t prev_exact = c->exact_ring[prev_slot];
            bool changed = (t->dirty_flag != 0u) && (t->exact_hash != prev_exact);
            c->dirty_this_frame = changed;

            if (changed) {
                eng->n_dirty++;
                c->dominant_rgba = t->dominant_rgba;
                c->edge_energy = t->edge_energy;
                c->luma_mean = t->luma_mean;

                /* Check if explained by global scroll consensus */
                bool is_scroll_tile = false;
                if (eng->scroll_detected) {
                    int16_t ptx = 0, pty = 0;
                    if (hashme_lookup(eng, t->exact_hash, &ptx, &pty) &&
                        (tx - ptx == eng->scroll_dx_tiles) &&
                        (ty - pty == eng->scroll_dy_tiles)) {
                        is_scroll_tile = true;
                    }
                }

                /* Cycle detection inside 32-frame ring buffer (period >= 2 changes, within 2.5s) */
                bool hit_cycle = false;
                bool hit_exact_cycle = false;
                uint32_t lookback = c->ring_count;
                if (lookback > ROSIE_TILE_RING_LEN) lookback = ROSIE_TILE_RING_LEN;
                for (uint32_t k = 2u; k <= lookback; k++) {
                    uint32_t slot = (c->ring_head + ROSIE_TILE_RING_LEN - k) % ROSIE_TILE_RING_LEN;
                    uint64_t age_us = (now_us >= c->time_ring_us[slot])
                                      ? (now_us - c->time_ring_us[slot]) : 0ULL;
                    if (age_us > 2500000ULL) continue;
                    if (c->exact_ring[slot] == t->exact_hash) {
                        hit_cycle = true;
                        hit_exact_cycle = true;
                        break;
                    }
                    if (t->edge_energy >= 4u &&
                        rosie_cu_hamming64(c->dhash_ring[slot], t->dhash) <= 1u &&
                        c->exact_ring[slot] != prev_exact) {
                        hit_cycle = true;
                        break;
                    }
                }

                /* Push into 32-frame ring buffer */
                c->exact_ring[c->ring_head] = t->exact_hash;
                c->dhash_ring[c->ring_head] = t->dhash;
                c->time_ring_us[c->ring_head] = now_us;
                c->ring_head = (c->ring_head + 1u) % ROSIE_TILE_RING_LEN;
                if (c->ring_count < ROSIE_TILE_RING_LEN) c->ring_count++;

                if (c->continuous_flips == 0u) c->stream_start_us = now_us;
                c->continuous_flips++;
                c->last_change_us = now_us;

                if (is_scroll_tile) {
                    c->cls = ROSIE_TILE_SCROLL_SHIFT;
                    c->last_static_exact = t->exact_hash;
                    c->last_static_dhash = t->dhash;
                    c->continuous_flips = 0u;
                    c->cycle_hits = 0u;
                } else if (hit_cycle) {
                    c->cycle_hits++;
                    /* Exact A->B->A repeat within 2.5s (e.g. 1 Hz blinking cursor) mutes immediately */
                    if (hit_exact_cycle || c->cycle_hits >= 2u) {
                        c->cls = ROSIE_TILE_CYCLIC_ANIM;
                    } else if (c->cls != ROSIE_TILE_MEDIA_STREAM) {
                        c->cls = ROSIE_TILE_TRANSIENT;
                    }
                } else {
                    uint64_t stream_dur = (now_us >= c->stream_start_us)
                                          ? (now_us - c->stream_start_us) : 0ULL;
                    if (c->cls == ROSIE_TILE_MEDIA_STREAM ||
                        (c->continuous_flips >= 12u && stream_dur >= media_us)) {
                        c->cls = ROSIE_TILE_MEDIA_STREAM;
                    } else if (c->cls != ROSIE_TILE_CYCLIC_ANIM) {
                        c->cls = ROSIE_TILE_TRANSIENT;
                    }
                }
            } else {
                /* Quiet frame for this tile: check settle transition */
                uint64_t quiet_us = (now_us >= c->last_change_us)
                                    ? (now_us - c->last_change_us) : 0ULL;
                if (c->cls == ROSIE_TILE_SEMANTIC_EVENT || c->cls == ROSIE_TILE_SCROLL_SHIFT) {
                    c->cls = ROSIE_TILE_STATIC;
                } else if (c->cls == ROSIE_TILE_TRANSIENT && quiet_us >= settle_us) {
                    uint64_t cur_exact = prev_exact;
                    uint64_t cur_dhash = c->dhash_ring[prev_slot];
                    if (cur_exact != c->last_static_exact) {
                        c->cls = ROSIE_TILE_SEMANTIC_EVENT;
                        c->last_static_exact = cur_exact;
                        c->last_static_dhash = cur_dhash;
                    } else {
                        c->cls = ROSIE_TILE_STATIC;
                    }
                    c->continuous_flips = 0u;
                } else if ((c->cls == ROSIE_TILE_CYCLIC_ANIM || c->cls == ROSIE_TILE_MEDIA_STREAM) &&
                           quiet_us >= 2500000ULL) {
                    /* Animation/cursor/video stopped for > 2.5s -> release mute cleanly */
                    uint64_t cur_exact = prev_exact;
                    uint64_t cur_dhash = c->dhash_ring[prev_slot];
                    c->cls = ROSIE_TILE_STATIC;
                    c->last_static_exact = cur_exact;
                    c->last_static_dhash = cur_dhash;
                    c->continuous_flips = 0u;
                    c->cycle_hits = 0u;
                }
            }

            switch (c->cls) {
                case ROSIE_TILE_STATIC:         eng->n_static++; break;
                case ROSIE_TILE_CYCLIC_ANIM:    eng->n_cyclic++; break;
                case ROSIE_TILE_MEDIA_STREAM:   eng->n_media++; break;
                case ROSIE_TILE_TEXT_STREAM:    eng->n_text_stream++; break;
                case ROSIE_TILE_SCROLL_SHIFT:   eng->n_scroll++; break;
                case ROSIE_TILE_SEMANTIC_EVENT: eng->n_semantic++; break;
                default: break;
            }
        }
    }

    /* Phase C: Rebuild O(1) HashME spatial table for NEXT frame (only textured tiles). */
    eng->hashme_stamp++;
    if (eng->hashme_stamp == 0u) {
        memset(eng->hashme_tbl, 0, ((size_t)eng->hashme_mask + 1u) * sizeof(RosieHashMeSlot));
        eng->hashme_stamp = 1u;
    }
    for (int32_t ty = 0; ty < eng->rows; ty++) {
        for (int32_t tx = 0; tx < eng->cols; tx++) {
            size_t idx = (size_t)ty * (size_t)eng->cols + (size_t)tx;
            if (idx >= total) continue;
            const RosieTileCell *c = &eng->cells[idx];
            if (c->edge_energy >= 3u) {
                uint32_t cur_slot = (c->ring_head + ROSIE_TILE_RING_LEN - 1u) % ROSIE_TILE_RING_LEN;
                hashme_insert(eng, c->exact_ring[cur_slot], (int16_t)tx, (int16_t)ty);
            }
        }
    }

    eng->frame_count++;
    eng->process_us = (double)(rosie_cu_monotonic_us() - t_start);
}

const RosieTileCell *rosie_cu_tiles_get(const RosieCuTileEngine *eng, int32_t tx, int32_t ty) {
    if (!eng || !eng->cells || tx < 0 || ty < 0 || tx >= eng->cols || ty >= eng->rows) return NULL;
    return &eng->cells[(size_t)ty * (size_t)eng->cols + (size_t)tx];
}

bool rosie_cu_tiles_has_semantic_event(const RosieCuTileEngine *eng) {
    return eng && eng->n_semantic > 0u;
}
