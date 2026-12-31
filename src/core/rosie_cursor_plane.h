/* Pure C17 Client-Side Hardware Cursor Plane Core (`src/core/rosie_cursor_plane.{h,c}`).
 *
 * ZERO OS/GUI headers — compiles identically across Linux, Windows, macOS, and ASan/UBSan tests.
 * Provides:
 *   - 64-bit FNV-1a cursor sprite deduplication (0 bytes/sec when cursor shape is unchanged)
 *   - Hard 64x64 RGBA (16 KB) anti-DoS cap & strict hotspot clamping
 *   - Atomic anti-double-cursor contract: host compositor cursor baking is NEVER disabled unless
 *     BOTH the client AND the active host capture backend support shape separation cleanly!
 *   - Endian-safe binary pack/unpack for `VWP_MSG_CURSOR_SHAPE` (0x2D).
 */
#ifndef ROSIE_CORE_CURSOR_PLANE_H
#define ROSIE_CORE_CURSOR_PLANE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_CURSOR_MAX_DIM   64u
#define ROSIE_CURSOR_MAX_BYTES (ROSIE_CURSOR_MAX_DIM * ROSIE_CURSOR_MAX_DIM * 4u) /* 16384 B */
#define ROSIE_CURSOR_WIRE_HDR  18u

typedef struct {
    uint64_t hash;
    uint16_t width;
    uint16_t height;
    int16_t  hot_x;
    int16_t  hot_y;
    bool     visible;
    uint8_t  rgba[ROSIE_CURSOR_MAX_BYTES]; /* Premultiplied or straight RGBA8, len = width*height*4 */
} RosieCursorShape;

typedef struct {
    bool     has_sent;
    uint64_t last_hash;
    uint16_t last_w;
    uint16_t last_h;
    int16_t  last_hot_x;
    int16_t  last_hot_y;
    bool     last_visible;
} RosieCursorDeduper;

void rosie_cursor_deduper_reset(RosieCursorDeduper *d);

/* Compute deterministic 64-bit FNV-1a hash of cursor shape + hotspot + visibility. */
uint64_t rosie_cursor_shape_hash(const uint8_t *rgba,
                                 uint16_t       width,
                                 uint16_t       height,
                                 int16_t        hot_x,
                                 int16_t        hot_y,
                                 bool           visible);

/* Populate `out` from raw RGBA8 cursor pixels (clamping hotspot, validating bounds <= 64x64).
 * Returns true if valid AND different from deduper's last emitted shape (false if unchanged or invalid). */
bool rosie_cursor_deduper_update(RosieCursorDeduper *d,
                                 const uint8_t      *rgba,
                                 uint16_t            width,
                                 uint16_t            height,
                                 int16_t             hot_x,
                                 int16_t             hot_y,
                                 bool                visible,
                                 RosieCursorShape   *out);

/* Atomic Anti-Double-Cursor Contract:
 * Returns true ONLY when BOTH the connected client advertises client-side cursor plane support
 * AND the host's active capture backend can extract cursor shapes separately! */
bool rosie_cursor_plane_should_hide_host(bool client_supports_cursor_plane,
                                         bool backend_supports_separate_shape);

/* Endian-safe binary wire serializer for `VWP_MSG_CURSOR_SHAPE` payload.
 * Returns bytes written into `out` (0 on invalid shape or insufficient `cap`). */
size_t rosie_cursor_shape_pack(const RosieCursorShape *shape, uint8_t *out, size_t cap);

/* Strict bounds-checked wire deserializer (rejects w/h > 64, truncated/oversized RGBA, mismatched dims). */
bool rosie_cursor_shape_unpack(const uint8_t *buf, size_t len, RosieCursorShape *out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CURSOR_PLANE_H */
