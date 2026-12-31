/* Pure C17 Client-Side Hardware Cursor Plane Core implementation. */
#include "core/rosie_cursor_plane.h"

#include <string.h>

static inline void put_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void put_u64_le(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
}

static inline uint16_t get_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint64_t get_u64_le(const uint8_t *p) {
    uint64_t v = 0u;
    for (int i = 0; i < 8; i++) v |= ((uint64_t)p[i] << (i * 8));
    return v;
}

static bool dims_valid(uint16_t w, uint16_t h, bool visible) {
    if (w > ROSIE_CURSOR_MAX_DIM || h > ROSIE_CURSOR_MAX_DIM) return false;
    if ((w == 0u) != (h == 0u)) return false;
    if (visible && (w == 0u || h == 0u)) return false;
    return true;
}

static int16_t clamp_hot(int16_t hot, uint16_t dim) {
    if (dim == 0u) return 0;
    if (hot < 0) return 0;
    if ((uint16_t)hot >= dim) return (int16_t)(dim - 1u);
    return hot;
}

void rosie_cursor_deduper_reset(RosieCursorDeduper *d) {
    if (!d) return;
    memset(d, 0, sizeof(*d));
}

uint64_t rosie_cursor_shape_hash(const uint8_t *rgba,
                                 uint16_t       width,
                                 uint16_t       height,
                                 int16_t        hot_x,
                                 int16_t        hot_y,
                                 bool           visible) {
    uint64_t h = 14695981039346656037ULL;
    uint8_t meta[9];
    put_u16_le(meta + 0, width);
    put_u16_le(meta + 2, height);
    put_u16_le(meta + 4, (uint16_t)hot_x);
    put_u16_le(meta + 6, (uint16_t)hot_y);
    meta[8] = visible ? 1u : 0u;
    for (size_t i = 0u; i < sizeof(meta); i++) {
        h ^= (uint64_t)meta[i];
        h *= 1099511628211ULL;
    }
    if (rgba && visible && width > 0u && height > 0u &&
        width <= ROSIE_CURSOR_MAX_DIM && height <= ROSIE_CURSOR_MAX_DIM) {
        size_t n = (size_t)width * (size_t)height * 4u;
        for (size_t i = 0u; i < n; i++) {
            h ^= (uint64_t)rgba[i];
            h *= 1099511628211ULL;
        }
    }
    return h;
}

bool rosie_cursor_deduper_update(RosieCursorDeduper *d,
                                 const uint8_t      *rgba,
                                 uint16_t            width,
                                 uint16_t            height,
                                 int16_t             hot_x,
                                 int16_t             hot_y,
                                 bool                visible,
                                 RosieCursorShape   *out) {
    if (!d || !out) return false;
    if (!visible) {
        width  = 0u;
        height = 0u;
        hot_x  = 0;
        hot_y  = 0;
    } else {
        if (!rgba || !dims_valid(width, height, true)) return false;
        hot_x = clamp_hot(hot_x, width);
        hot_y = clamp_hot(hot_y, height);
    }

    uint64_t h = rosie_cursor_shape_hash(rgba, width, height, hot_x, hot_y, visible);
    if (d->has_sent && d->last_hash == h &&
        d->last_w == width && d->last_h == height &&
        d->last_hot_x == hot_x && d->last_hot_y == hot_y &&
        d->last_visible == visible) {
        return false;
    }

    memset(out, 0, sizeof(*out));
    out->hash    = h;
    out->width   = width;
    out->height  = height;
    out->hot_x   = hot_x;
    out->hot_y   = hot_y;
    out->visible = visible;
    if (visible && width > 0u && height > 0u) {
        memcpy(out->rgba, rgba, (size_t)width * (size_t)height * 4u);
    }

    d->has_sent     = true;
    d->last_hash    = h;
    d->last_w       = width;
    d->last_h       = height;
    d->last_hot_x   = hot_x;
    d->last_hot_y   = hot_y;
    d->last_visible = visible;
    return true;
}

bool rosie_cursor_plane_should_hide_host(bool client_supports_cursor_plane,
                                         bool backend_supports_separate_shape) {
    return client_supports_cursor_plane && backend_supports_separate_shape;
}

size_t rosie_cursor_shape_pack(const RosieCursorShape *shape, uint8_t *out, size_t cap) {
    if (!shape || !out) return 0u;
    if (!dims_valid(shape->width, shape->height, shape->visible)) return 0u;
    uint16_t w = shape->visible ? shape->width  : 0u;
    uint16_t h = shape->visible ? shape->height : 0u;
    int16_t hx = shape->visible ? clamp_hot(shape->hot_x, w) : 0;
    int16_t hy = shape->visible ? clamp_hot(shape->hot_y, h) : 0;
    size_t px_bytes = (size_t)w * (size_t)h * 4u;
    size_t total    = ROSIE_CURSOR_WIRE_HDR + px_bytes;
    if (cap < total) return 0u;

    uint64_t hash = shape->hash ? shape->hash : rosie_cursor_shape_hash(shape->rgba, w, h, hx, hy, shape->visible);
    put_u64_le(out + 0, hash);
    put_u16_le(out + 8, w);
    put_u16_le(out + 10, h);
    put_u16_le(out + 12, (uint16_t)hx);
    put_u16_le(out + 14, (uint16_t)hy);
    out[16] = shape->visible ? 1u : 0u;
    out[17] = 0u;
    if (px_bytes > 0u) {
        memcpy(out + ROSIE_CURSOR_WIRE_HDR, shape->rgba, px_bytes);
    }
    return total;
}

bool rosie_cursor_shape_unpack(const uint8_t *buf, size_t len, RosieCursorShape *out) {
    if (!buf || !out || len < ROSIE_CURSOR_WIRE_HDR) return false;
    uint64_t hash    = get_u64_le(buf + 0);
    uint16_t w       = get_u16_le(buf + 8);
    uint16_t h       = get_u16_le(buf + 10);
    int16_t  hot_x   = (int16_t)get_u16_le(buf + 12);
    int16_t  hot_y   = (int16_t)get_u16_le(buf + 14);
    uint8_t  vis_u8  = buf[16];
    if (vis_u8 > 1u) return false;
    bool visible = (vis_u8 == 1u);
    if (!dims_valid(w, h, visible)) return false;

    size_t px_bytes = visible ? ((size_t)w * (size_t)h * 4u) : 0u;
    if (len != ROSIE_CURSOR_WIRE_HDR + px_bytes) return false;

    memset(out, 0, sizeof(*out));
    out->hash    = hash;
    out->width   = visible ? w : 0u;
    out->height  = visible ? h : 0u;
    out->hot_x   = visible ? clamp_hot(hot_x, w) : 0;
    out->hot_y   = visible ? clamp_hot(hot_y, h) : 0;
    out->visible = visible;
    if (px_bytes > 0u) {
        memcpy(out->rgba, buf + ROSIE_CURSOR_WIRE_HDR, px_bytes);
    }
    return true;
}
