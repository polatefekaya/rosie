/* Pure C17 Zero-Dependency Fast Baseline JPEG Encoder & RGBA Downscaler implementation.
 *
 * Implements ITU-T T.81 Baseline DCT 4:2:0 JPEG with AA&N fast 2D-DCT, Annex K Huffman tables,
 * and optional `libturbojpeg` SIMD acceleration behind the Open/Closed `RosieScreenEncoder` vtable.
 */
#include "core/rosie_jpeg.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef ROSIE_HAS_TURBOJPEG
#include <turbojpeg.h>
#endif

/* =========================================================================
 * 1. Fast Integer Bilinear RGBA8 Downscaler
 * ========================================================================= */

bool rosie_rgba_downscale(const uint8_t *src_rgba,
                          int32_t        src_w,
                          int32_t        src_h,
                          int32_t        src_stride,
                          uint8_t       *dst_rgba,
                          int32_t        dst_w,
                          int32_t        dst_h) {
    if (!src_rgba || !dst_rgba || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
        return false;
    }
    if (src_stride < src_w * 4) return false;

    if (src_w == dst_w && src_h == dst_h) {
        size_t row_bytes = (size_t)dst_w * 4u;
        for (int32_t y = 0; y < dst_h; y++) {
            memcpy(dst_rgba + (size_t)y * row_bytes,
                   src_rgba + (size_t)y * (size_t)src_stride,
                   row_bytes);
        }
        return true;
    }

    /* Ultra-fast 2:1 box-average path (e.g. 2560x1440 -> 1280x720, 1920x1080 -> 960x540). */
    if (src_w == dst_w * 2 && src_h == dst_h * 2) {
        for (int32_t dy = 0; dy < dst_h; dy++) {
            const uint8_t *r0  = src_rgba + (size_t)(dy * 2)     * (size_t)src_stride;
            const uint8_t *r1  = src_rgba + (size_t)(dy * 2 + 1) * (size_t)src_stride;
            uint8_t       *out = dst_rgba + (size_t)dy * (size_t)dst_w * 4u;
            for (int32_t dx = 0; dx < dst_w; dx++) {
                out[0] = (uint8_t)((r0[0] + r0[4] + r1[0] + r1[4] + 2u) >> 2);
                out[1] = (uint8_t)((r0[1] + r0[5] + r1[1] + r1[5] + 2u) >> 2);
                out[2] = (uint8_t)((r0[2] + r0[6] + r1[2] + r1[6] + 2u) >> 2);
                out[3] = 255u;
                r0  += 8;
                r1  += 8;
                out += 4;
            }
        }
        return true;
    }

    /* 16.16 fixed-point center-aligned bilinear sampling for crisp desktop text. */
    uint32_t step_x = (uint32_t)(((uint64_t)src_w << 16) / (uint64_t)dst_w);
    uint32_t step_y = (uint32_t)(((uint64_t)src_h << 16) / (uint64_t)dst_h);

    /* Precompute X lookup indices & weights once (keeps inner row loop branch-minimal). */
    int32_t  *x0_lut = (int32_t *)malloc((size_t)dst_w * sizeof(int32_t));
    int32_t  *x1_lut = (int32_t *)malloc((size_t)dst_w * sizeof(int32_t));
    uint32_t *wx_lut = (uint32_t *)malloc((size_t)dst_w * sizeof(uint32_t));
    if (!x0_lut || !x1_lut || !wx_lut) {
        free(x0_lut);
        free(x1_lut);
        free(wx_lut);
        return false;
    }

    for (int32_t dx = 0; dx < dst_w; dx++) {
        uint64_t sx = ((uint64_t)dx * (uint64_t)step_x) + (step_x >> 1);
        if (sx >= (1u << 15)) sx -= (1u << 15);
        else sx = 0u;
        int32_t ix = (int32_t)(sx >> 16);
        uint32_t fx = (uint32_t)((sx >> 8) & 0xFFu);
        if (ix >= src_w - 1) {
            ix = src_w - 1;
            fx = 0u;
        }
        x0_lut[dx] = ix * 4;
        x1_lut[dx] = (ix + 1 < src_w ? ix + 1 : ix) * 4;
        wx_lut[dx] = fx;
    }

    for (int32_t dy = 0; dy < dst_h; dy++) {
        uint64_t sy = ((uint64_t)dy * (uint64_t)step_y) + (step_y >> 1);
        if (sy >= (1u << 15)) sy -= (1u << 15);
        else sy = 0u;
        int32_t iy = (int32_t)(sy >> 16);
        uint32_t fy = (uint32_t)((sy >> 8) & 0xFFu);
        if (iy >= src_h - 1) {
            iy = src_h - 1;
            fy = 0u;
        }
        uint32_t ify = 256u - fy;
        const uint8_t *row0 = src_rgba + (size_t)iy * (size_t)src_stride;
        const uint8_t *row1 = src_rgba + (size_t)(iy + 1 < src_h ? iy + 1 : iy) * (size_t)src_stride;
        uint8_t       *out  = dst_rgba + (size_t)dy * (size_t)dst_w * 4u;

        for (int32_t dx = 0; dx < dst_w; dx++) {
            int32_t  o0  = x0_lut[dx];
            int32_t  o1  = x1_lut[dx];
            uint32_t fx  = wx_lut[dx];
            uint32_t ifx = 256u - fx;
            uint32_t w00 = ifx * ify;
            uint32_t w10 = fx  * ify;
            uint32_t w01 = ifx * fy;
            uint32_t w11 = fx  * fy;

            out[0] = (uint8_t)((row0[o0 + 0] * w00 + row0[o1 + 0] * w10 +
                                row1[o0 + 0] * w01 + row1[o1 + 0] * w11 + 32768u) >> 16);
            out[1] = (uint8_t)((row0[o0 + 1] * w00 + row0[o1 + 1] * w10 +
                                row1[o0 + 1] * w01 + row1[o1 + 1] * w11 + 32768u) >> 16);
            out[2] = (uint8_t)((row0[o0 + 2] * w00 + row0[o1 + 2] * w10 +
                                row1[o0 + 2] * w01 + row1[o1 + 2] * w11 + 32768u) >> 16);
            out[3] = 255u;
            out += 4;
        }
    }

    free(x0_lut);
    free(x1_lut);
    free(wx_lut);
    return true;
}

/* =========================================================================
 * 2. Pure-C17 Baseline DCT 4:2:0 JPEG Bitstream Writer (ITU-T T.81)
 * ========================================================================= */

static const uint8_t k_zigzag[64] = {
     0,  1,  5,  6, 14, 15, 27, 28,
     2,  4,  7, 13, 16, 26, 29, 42,
     3,  8, 12, 17, 25, 30, 41, 43,
     9, 11, 18, 24, 31, 40, 44, 53,
    10, 19, 23, 32, 39, 45, 52, 54,
    20, 22, 33, 38, 46, 51, 55, 60,
    21, 34, 37, 47, 50, 56, 59, 61,
    35, 36, 48, 49, 57, 58, 62, 63
};

/* Standard ITU-T T.81 Annex K quantization tables (natural order). */
static const uint8_t k_std_y_qt[64] = {
    16, 11, 10, 16,  24,  40,  51,  61,
    12, 12, 14, 19,  26,  58,  60,  55,
    14, 13, 16, 24,  40,  57,  69,  56,
    14, 17, 22, 29,  51,  87,  80,  62,
    18, 22, 37, 56,  68, 109, 103,  77,
    24, 35, 55, 64,  81, 104, 113,  92,
    49, 64, 78, 87, 103, 121, 120, 101,
    72, 92, 95, 98, 112, 100, 103,  99
};

static const uint8_t k_std_uv_qt[64] = {
    17, 18, 24, 47, 99, 99, 99, 99,
    18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99,
    47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99
};

/* Standard Annex K Huffman tables */
static const uint8_t k_dc_y_nrcodes[16]  = { 0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0 };
static const uint8_t k_dc_y_values[12]   = { 0,1,2,3,4,5,6,7,8,9,10,11 };
static const uint8_t k_dc_uv_nrcodes[16] = { 0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0 };
static const uint8_t k_dc_uv_values[12]  = { 0,1,2,3,4,5,6,7,8,9,10,11 };

static const uint8_t k_ac_y_nrcodes[16] = { 0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,125 };
static const uint8_t k_ac_y_values[162] = {
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
    0x22,0x71,0x14,0x32,0x81,0x91,0xA1,0x08,0x23,0x42,0xB1,0xC1,0x15,0x52,0xD1,0xF0,
    0x24,0x33,0x62,0x72,0x82,0x09,0x0A,0x16,0x17,0x18,0x19,0x1A,0x25,0x26,0x27,0x28,
    0x29,0x2A,0x34,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
    0x4A,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
    0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,
    0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,0xC4,0xC5,
    0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,0xE1,0xE2,
    0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF1,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,
    0xF9,0xFA
};

static const uint8_t k_ac_uv_nrcodes[16] = { 0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,119 };
static const uint8_t k_ac_uv_values[162] = {
    0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
    0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xA1,0xB1,0xC1,0x09,0x23,0x33,0x52,0xF0,
    0x15,0x62,0x72,0xD1,0x0A,0x16,0x24,0x34,0xE1,0x25,0xF1,0x17,0x18,0x19,0x1A,0x26,
    0x27,0x28,0x29,0x2A,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,
    0x49,0x4A,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,
    0x69,0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,
    0xA6,0xA7,0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,
    0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,
    0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,
    0xF9,0xFA
};

typedef struct {
    uint16_t code;
    uint8_t  bits;
} HuffCode;

typedef struct {
    uint8_t *data;
    size_t   len;
    size_t   cap;
    uint32_t bitbuf;
    int      bitcnt;
    bool     oom;
} JpegWriter;

static bool jw_reserve(JpegWriter *w, size_t extra) {
    if (w->oom) return false;
    if (w->len + extra <= w->cap) return true;
    size_t ncap = w->cap ? w->cap * 2u : 16384u;
    while (ncap < w->len + extra) ncap *= 2u;
    uint8_t *nd = (uint8_t *)realloc(w->data, ncap);
    if (!nd) { w->oom = true; return false; }
    w->data = nd;
    w->cap  = ncap;
    return true;
}

static inline void jw_put_byte(JpegWriter *w, uint8_t b) {
    if (jw_reserve(w, 1u)) w->data[w->len++] = b;
}

static inline void jw_put_u16_be(JpegWriter *w, uint16_t v) {
    if (jw_reserve(w, 2u)) {
        w->data[w->len++] = (uint8_t)(v >> 8);
        w->data[w->len++] = (uint8_t)(v & 0xFFu);
    }
}

static inline void jw_put_bytes(JpegWriter *w, const uint8_t *p, size_t n) {
    if (n > 0u && jw_reserve(w, n)) {
        memcpy(w->data + w->len, p, n);
        w->len += n;
    }
}

static inline void jw_put_bits(JpegWriter *w, uint32_t code, int nbits) {
    w->bitbuf = (w->bitbuf << nbits) | (code & ((1u << nbits) - 1u));
    w->bitcnt += nbits;
    while (w->bitcnt >= 8) {
        w->bitcnt -= 8;
        uint8_t b = (uint8_t)((w->bitbuf >> w->bitcnt) & 0xFFu);
        jw_put_byte(w, b);
        if (b == 0xFFu) jw_put_byte(w, 0x00u); /* JPEG entropy byte stuffing */
    }
}

static void jw_flush_bits(JpegWriter *w) {
    if (w->bitcnt > 0) {
        jw_put_bits(w, 0x7Fu, 8 - w->bitcnt);
    }
}

static void build_huff_table(const uint8_t nrcodes[16], const uint8_t *vals, HuffCode out[256]) {
    memset(out, 0, 256u * sizeof(HuffCode));
    uint16_t code = 0u;
    size_t idx = 0u;
    for (int bits = 1; bits <= 16; bits++) {
        int cnt = (int)nrcodes[bits - 1];
        for (int i = 0; i < cnt; i++) {
            uint8_t sym = vals[idx++];
            out[sym].code = code++;
            out[sym].bits = (uint8_t)bits;
        }
        code <<= 1;
    }
}

static void write_dht(JpegWriter *w, uint8_t cls_id, const uint8_t nrcodes[16],
                      const uint8_t *vals, size_t nvals) {
    jw_put_u16_be(w, 0xFFC4u);
    jw_put_u16_be(w, (uint16_t)(2u + 1u + 16u + nvals));
    jw_put_byte(w, cls_id);
    jw_put_bytes(w, nrcodes, 16u);
    jw_put_bytes(w, vals, nvals);
}

/* AA&N fast floating-point 8x8 DCT + quantization + Huffman encode of one 8x8 block. */
static void encode_block_8x8(JpegWriter *w, float data[64], const float fdtbl[64],
                             int *dc_prev, const HuffCode h_dc[256], const HuffCode h_ac[256]) {
    /* Pass 1: rows */
    for (int row = 0; row < 64; row += 8) {
        float t0 = data[row + 0] + data[row + 7];
        float t7 = data[row + 0] - data[row + 7];
        float t1 = data[row + 1] + data[row + 6];
        float t6 = data[row + 1] - data[row + 6];
        float t2 = data[row + 2] + data[row + 5];
        float t5 = data[row + 2] - data[row + 5];
        float t3 = data[row + 3] + data[row + 4];
        float t4 = data[row + 3] - data[row + 4];

        float t10 = t0 + t3, t13 = t0 - t3;
        float t11 = t1 + t2, t12 = t1 - t2;

        data[row + 0] = t10 + t11;
        data[row + 4] = t10 - t11;

        float z1 = (t12 + t13) * 0.707106781f;
        data[row + 2] = t13 + z1;
        data[row + 6] = t13 - z1;

        t10 = t4 + t5;
        t11 = t5 + t6;
        t12 = t6 + t7;

        float z5 = (t10 - t12) * 0.382683433f;
        float z2 = 0.541196100f * t10 + z5;
        float z4 = 1.306562965f * t12 + z5;
        float z3 = t11 * 0.707106781f;

        float z11 = t7 + z3, z13 = t7 - z3;
        data[row + 5] = z13 + z2;
        data[row + 3] = z13 - z2;
        data[row + 1] = z11 + z4;
        data[row + 7] = z11 - z4;
    }

    /* Pass 2: columns */
    for (int col = 0; col < 8; col++) {
        float t0 = data[col + 0]  + data[col + 56];
        float t7 = data[col + 0]  - data[col + 56];
        float t1 = data[col + 8]  + data[col + 48];
        float t6 = data[col + 8]  - data[col + 48];
        float t2 = data[col + 16] + data[col + 40];
        float t5 = data[col + 16] - data[col + 40];
        float t3 = data[col + 24] + data[col + 32];
        float t4 = data[col + 24] - data[col + 32];

        float t10 = t0 + t3, t13 = t0 - t3;
        float t11 = t1 + t2, t12 = t1 - t2;

        data[col + 0]  = t10 + t11;
        data[col + 32] = t10 - t11;

        float z1 = (t12 + t13) * 0.707106781f;
        data[col + 16] = t13 + z1;
        data[col + 48] = t13 - z1;

        t10 = t4 + t5;
        t11 = t5 + t6;
        t12 = t6 + t7;

        float z5 = (t10 - t12) * 0.382683433f;
        float z2 = 0.541196100f * t10 + z5;
        float z4 = 1.306562965f * t12 + z5;
        float z3 = t11 * 0.707106781f;

        float z11 = t7 + z3, z13 = t7 - z3;
        data[col + 40] = z13 + z2;
        data[col + 24] = z13 - z2;
        data[col + 8]  = z11 + z4;
        data[col + 56] = z11 - z4;
    }

    int zz[64];
    for (int i = 0; i < 64; i++) {
        float v = data[i] * fdtbl[i];
        zz[k_zigzag[i]] = (int)(v >= 0.0f ? (v + 0.5f) : (v - 0.5f));
    }

    /* DC differential coding */
    int diff = zz[0] - *dc_prev;
    *dc_prev = zz[0];
    if (diff == 0) {
        jw_put_bits(w, h_dc[0].code, h_dc[0].bits);
    } else {
        int abs_d = diff < 0 ? -diff : diff;
        int bits  = 0;
        for (int t = abs_d; t > 0; t >>= 1) bits++;
        if (bits > 11) bits = 11;
        uint32_t mag = (diff < 0) ? (uint32_t)(diff + ((1 << bits) - 1)) : (uint32_t)diff;
        jw_put_bits(w, h_dc[bits].code, h_dc[bits].bits);
        jw_put_bits(w, mag, bits);
    }

    /* AC run-length coding */
    int last_nz = 63;
    while (last_nz > 0 && zz[last_nz] == 0) last_nz--;
    if (last_nz == 0) {
        jw_put_bits(w, h_ac[0x00].code, h_ac[0x00].bits); /* EOB */
        return;
    }

    int i = 1;
    while (i <= last_nz) {
        int run = 0;
        while (zz[i] == 0 && run < 16) { run++; i++; }
        if (run == 16) {
            jw_put_bits(w, h_ac[0xF0].code, h_ac[0xF0].bits); /* ZRL */
            continue;
        }
        int val = zz[i++];
        int av  = val < 0 ? -val : val;
        int bits = 0;
        for (int t = av; t > 0; t >>= 1) bits++;
        if (bits > 10) bits = 10;
        uint8_t sym = (uint8_t)((run << 4) | bits);
        uint32_t mag = (val < 0) ? (uint32_t)(val + ((1 << bits) - 1)) : (uint32_t)val;
        jw_put_bits(w, h_ac[sym].code, h_ac[sym].bits);
        jw_put_bits(w, mag, bits);
    }
    if (last_nz != 63) {
        jw_put_bits(w, h_ac[0x00].code, h_ac[0x00].bits); /* EOB */
    }
}

bool rosie_jpeg_encode_rgba(const uint8_t *rgba,
                            int32_t        width,
                            int32_t        height,
                            int32_t        stride,
                            int            quality,
                            uint8_t      **out_buf,
                            size_t        *out_len) {
    if (!rgba || !out_buf || !out_len || width <= 0 || height <= 0 || stride < width * 4) {
        return false;
    }
    if (width > 16384 || height > 16384) return false;
    *out_buf = NULL;
    *out_len = 0u;

    if (quality < 10) quality = 10;
    if (quality > 95) quality = 95;
    int qscale = (quality < 50) ? (5000 / quality) : (200 - quality * 2);

    /* AA&N scaling factors */
    static const float k_aan[8] = {
        1.0f, 1.387039845f, 1.306562965f, 1.175875602f,
        1.0f, 0.785694958f, 0.541196100f, 0.275899379f
    };

    uint8_t y_qt_zz[64], uv_qt_zz[64];
    float   y_fdtbl[64], uv_fdtbl[64];
    for (int i = 0; i < 64; i++) {
        int yv = ((int)k_std_y_qt[i] * qscale + 50) / 100;
        int uv = ((int)k_std_uv_qt[i] * qscale + 50) / 100;
        if (yv < 1) yv = 1; else if (yv > 255) yv = 255;
        if (uv < 1) uv = 1; else if (uv > 255) uv = 255;
        y_qt_zz[k_zigzag[i]]  = (uint8_t)yv;
        uv_qt_zz[k_zigzag[i]] = (uint8_t)uv;
        int r = i >> 3, c = i & 7;
        float denom = 8.0f * k_aan[r] * k_aan[c];
        y_fdtbl[i]  = 1.0f / (denom * (float)yv);
        uv_fdtbl[i] = 1.0f / (denom * (float)uv);
    }

    HuffCode h_dc_y[256], h_ac_y[256], h_dc_uv[256], h_ac_uv[256];
    build_huff_table(k_dc_y_nrcodes,  k_dc_y_values,  h_dc_y);
    build_huff_table(k_ac_y_nrcodes,  k_ac_y_values,  h_ac_y);
    build_huff_table(k_dc_uv_nrcodes, k_dc_uv_values, h_dc_uv);
    build_huff_table(k_ac_uv_nrcodes, k_ac_uv_values, h_ac_uv);

    JpegWriter w;
    memset(&w, 0, sizeof(w));
    size_t est = (size_t)width * (size_t)height / 6u + 4096u;
    if (!jw_reserve(&w, est)) return false;

    /* SOI + APP0 (JFIF 1.01) */
    jw_put_u16_be(&w, 0xFFD8u);
    static const uint8_t k_jfif[18] = {
        0xFF,0xE0, 0x00,0x10, 'J','F','I','F',0x00, 0x01,0x01, 0x00, 0x00,0x01, 0x00,0x01, 0x00,0x00
    };
    jw_put_bytes(&w, k_jfif, sizeof(k_jfif));

    /* DQT (table 0 = Y, table 1 = CbCr) */
    jw_put_u16_be(&w, 0xFFDBu);
    jw_put_u16_be(&w, 2u + 65u + 65u);
    jw_put_byte(&w, 0x00u);
    jw_put_bytes(&w, y_qt_zz, 64u);
    jw_put_byte(&w, 0x01u);
    jw_put_bytes(&w, uv_qt_zz, 64u);

    /* SOF0 (Baseline DCT, 8-bit, 3 components, 4:2:0 subsampling: Y=2x2, Cb=1x1, Cr=1x1) */
    jw_put_u16_be(&w, 0xFFC0u);
    jw_put_u16_be(&w, 17u);
    jw_put_byte(&w, 8u);
    jw_put_u16_be(&w, (uint16_t)height);
    jw_put_u16_be(&w, (uint16_t)width);
    jw_put_byte(&w, 3u);
    jw_put_byte(&w, 1u); jw_put_byte(&w, 0x22u); jw_put_byte(&w, 0u); /* Y  */
    jw_put_byte(&w, 2u); jw_put_byte(&w, 0x11u); jw_put_byte(&w, 1u); /* Cb */
    jw_put_byte(&w, 3u); jw_put_byte(&w, 0x11u); jw_put_byte(&w, 1u); /* Cr */

    /* DHT */
    write_dht(&w, 0x00u, k_dc_y_nrcodes,  k_dc_y_values,  sizeof(k_dc_y_values));
    write_dht(&w, 0x10u, k_ac_y_nrcodes,  k_ac_y_values,  sizeof(k_ac_y_values));
    write_dht(&w, 0x01u, k_dc_uv_nrcodes, k_dc_uv_values, sizeof(k_dc_uv_values));
    write_dht(&w, 0x11u, k_ac_uv_nrcodes, k_ac_uv_values, sizeof(k_ac_uv_values));

    /* SOS */
    static const uint8_t k_sos[14] = {
        0xFF,0xDA, 0x00,0x0C, 0x03, 0x01,0x00, 0x02,0x11, 0x03,0x11, 0x00,0x3F,0x00
    };
    jw_put_bytes(&w, k_sos, sizeof(k_sos));

    int dc_y = 0, dc_cb = 0, dc_cr = 0;
    float y_blk[4][64], cb_blk[64], cr_blk[64];

    for (int32_t my = 0; my < height; my += 16) {
        for (int32_t mx = 0; mx < width; mx += 16) {
            /* Fill 4 Y 8x8 blocks + averaged 8x8 Cb & Cr blocks (4:2:0) */
            for (int cy = 0; cy < 8; cy++) {
                int32_t py0 = my + cy * 2;
                int32_t py1 = py0 + 1;
                if (py0 >= height) py0 = height - 1;
                if (py1 >= height) py1 = height - 1;
                const uint8_t *r0 = rgba + (size_t)py0 * (size_t)stride;
                const uint8_t *r1 = rgba + (size_t)py1 * (size_t)stride;

                int by = (cy >= 4) ? 2 : 0;
                int ly = (cy & 3) * 2;

                for (int cx = 0; cx < 8; cx++) {
                    int32_t px0 = mx + cx * 2;
                    int32_t px1 = px0 + 1;
                    if (px0 >= width) px0 = width - 1;
                    if (px1 >= width) px1 = width - 1;

                    const uint8_t *p00 = r0 + (size_t)px0 * 4u;
                    const uint8_t *p10 = r0 + (size_t)px1 * 4u;
                    const uint8_t *p01 = r1 + (size_t)px0 * 4u;
                    const uint8_t *p11 = r1 + (size_t)px1 * 4u;

                    int bx = (cx >= 4) ? 1 : 0;
                    int lx = (cx & 3) * 2;
                    int bi = by + bx;
                    int o0 = ly * 8 + lx;
                    int o1 = (ly + 1) * 8 + lx;

                    y_blk[bi][o0 + 0] =  0.2990f * p00[0] + 0.5870f * p00[1] + 0.1140f * p00[2] - 128.0f;
                    y_blk[bi][o0 + 1] =  0.2990f * p10[0] + 0.5870f * p10[1] + 0.1140f * p10[2] - 128.0f;
                    y_blk[bi][o1 + 0] =  0.2990f * p01[0] + 0.5870f * p01[1] + 0.1140f * p01[2] - 128.0f;
                    y_blk[bi][o1 + 1] =  0.2990f * p11[0] + 0.5870f * p11[1] + 0.1140f * p11[2] - 128.0f;

                    float ar = 0.25f * (float)(p00[0] + p10[0] + p01[0] + p11[0]);
                    float ag = 0.25f * (float)(p00[1] + p10[1] + p01[1] + p11[1]);
                    float ab = 0.25f * (float)(p00[2] + p10[2] + p01[2] + p11[2]);
                    cb_blk[cy * 8 + cx] = -0.168736f * ar - 0.331264f * ag + 0.500000f * ab;
                    cr_blk[cy * 8 + cx] =  0.500000f * ar - 0.418688f * ag - 0.081312f * ab;
                }
            }

            encode_block_8x8(&w, y_blk[0], y_fdtbl,  &dc_y,  h_dc_y,  h_ac_y);
            encode_block_8x8(&w, y_blk[1], y_fdtbl,  &dc_y,  h_dc_y,  h_ac_y);
            encode_block_8x8(&w, y_blk[2], y_fdtbl,  &dc_y,  h_dc_y,  h_ac_y);
            encode_block_8x8(&w, y_blk[3], y_fdtbl,  &dc_y,  h_dc_y,  h_ac_y);
            encode_block_8x8(&w, cb_blk,   uv_fdtbl, &dc_cb, h_dc_uv, h_ac_uv);
            encode_block_8x8(&w, cr_blk,   uv_fdtbl, &dc_cr, h_dc_uv, h_ac_uv);
        }
    }

    jw_flush_bits(&w);
    jw_put_u16_be(&w, 0xFFD9u); /* EOI */

    if (w.oom || w.len < 64u) {
        free(w.data);
        return false;
    }
    *out_buf = w.data;
    *out_len = w.len;
    return true;
}

/* =========================================================================
 * 3. Open/Closed RosieScreenEncoder Vtables (Builtin C17 + Optional TurboJPEG)
 * ========================================================================= */

static bool builtin_encode_rgba(void *ctx, const uint8_t *rgba,
                                int32_t width, int32_t height, int32_t stride,
                                int quality, uint8_t **out_buf, size_t *out_len) {
    (void)ctx;
    return rosie_jpeg_encode_rgba(rgba, width, height, stride, quality, out_buf, out_len);
}

static const RosieScreenEncoder k_builtin_enc = {
    .name        = "c17-baseline-jpeg",
    .codec_id    = 1u,
    .encode_rgba = builtin_encode_rgba,
    .ctx         = NULL
};

const RosieScreenEncoder *rosie_screen_encoder_builtin(void) {
    return &k_builtin_enc;
}

#ifdef ROSIE_HAS_TURBOJPEG
static bool turbo_encode_rgba(void *ctx, const uint8_t *rgba,
                              int32_t width, int32_t height, int32_t stride,
                              int quality, uint8_t **out_buf, size_t *out_len) {
    (void)ctx;
    if (!rgba || !out_buf || !out_len || width <= 0 || height <= 0 || stride < width * 4) {
        return false;
    }
    if (quality < 10) quality = 10;
    if (quality > 95) quality = 95;
    tjhandle h = tjInitCompress();
    if (!h) {
        return rosie_jpeg_encode_rgba(rgba, width, height, stride, quality, out_buf, out_len);
    }
    unsigned char *tj_buf = NULL;
    unsigned long  tj_sz  = 0ul;
    int rc = tjCompress2(h, rgba, width, stride, height, TJPF_RGBA,
                         &tj_buf, &tj_sz, TJSAMP_420, quality,
                         TJFLAG_FASTDCT);
    tjDestroy(h);
    if (rc != 0 || !tj_buf || tj_sz == 0ul) {
        if (tj_buf) tjFree(tj_buf);
        return rosie_jpeg_encode_rgba(rgba, width, height, stride, quality, out_buf, out_len);
    }
    /* Copy into standard malloc() buffer so callers always free() uniformly (zero allocator mismatch!). */
    uint8_t *copy = (uint8_t *)malloc((size_t)tj_sz);
    if (!copy) {
        tjFree(tj_buf);
        return false;
    }
    memcpy(copy, tj_buf, (size_t)tj_sz);
    tjFree(tj_buf);
    *out_buf = copy;
    *out_len = (size_t)tj_sz;
    return true;
}

static const RosieScreenEncoder k_turbo_enc = {
    .name        = "libturbojpeg-simd",
    .codec_id    = 1u,
    .encode_rgba = turbo_encode_rgba,
    .ctx         = NULL
};

const RosieScreenEncoder *rosie_screen_encoder_fast(void) {
    return &k_turbo_enc;
}
#else
const RosieScreenEncoder *rosie_screen_encoder_fast(void) {
    return &k_builtin_enc;
}
#endif
