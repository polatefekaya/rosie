/* Pure C17 Unified Pluggable Inference Router, Drivers & Vision Pipeline
 * (`src/core/rosie_infer.c`).
 */
#include "core/rosie_infer.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * 1. Base64 & Pure-C17 Spec-Compliant Baseline JPEG Encoder (RGB888)
 * ========================================================================= */

bool rosie_base64_encode_str(const uint8_t *data, size_t len, RosieStr *out) {
    static const char k_b64[65] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!out) return false;
    if (!data || len == 0u) return true;
    size_t enc_len = ((len + 2u) / 3u) * 4u;
    char *buf = (char *)malloc(enc_len + 1u);
    if (!buf) return false;
    size_t j = 0u;
    for (size_t i = 0u; i < len; i += 3u) {
        uint32_t v = ((uint32_t)data[i]) << 16;
        if (i + 1u < len) v |= ((uint32_t)data[i + 1u]) << 8;
        if (i + 2u < len) v |= (uint32_t)data[i + 2u];
        buf[j++] = k_b64[(v >> 18) & 0x3Fu];
        buf[j++] = k_b64[(v >> 12) & 0x3Fu];
        buf[j++] = (i + 1u < len) ? k_b64[(v >> 6) & 0x3Fu] : '=';
        buf[j++] = (i + 2u < len) ? k_b64[v & 0x3Fu] : '=';
    }
    buf[j] = '\0';
    rosie_str_append_len(out, buf, j);
    free(buf);
    return true;
}

/* Compact standard baseline JPEG encoder (YCbCr 4:4:4, Annex K Huffman/Quant tables,
 * separable floating-point 8x8 DCT). Zero external libs, ~50-120 KB per desktop frame! */

typedef struct {
    uint8_t *buf;
    size_t   len;
    size_t   cap;
    uint32_t bitbuf;
    int      bitcnt;
} JpegWriter;

static bool jw_reserve(JpegWriter *w, size_t extra) {
    if (w->len + extra <= w->cap) return true;
    size_t ncap = w->cap ? w->cap * 2u : 16384u;
    while (ncap < w->len + extra) ncap *= 2u;
    uint8_t *nb = (uint8_t *)realloc(w->buf, ncap);
    if (!nb) return false;
    w->buf = nb;
    w->cap = ncap;
    return true;
}

static void jw_byte(JpegWriter *w, uint8_t b) {
    if (jw_reserve(w, 1u)) w->buf[w->len++] = b;
}

static void jw_u16(JpegWriter *w, uint16_t v) {
    jw_byte(w, (uint8_t)(v >> 8));
    jw_byte(w, (uint8_t)(v & 0xFFu));
}

static void jw_bits(JpegWriter *w, uint32_t bits, int nbits) {
    w->bitbuf = (w->bitbuf << nbits) | (bits & ((1u << nbits) - 1u));
    w->bitcnt += nbits;
    while (w->bitcnt >= 8) {
        w->bitcnt -= 8;
        uint8_t b = (uint8_t)((w->bitbuf >> w->bitcnt) & 0xFFu);
        jw_byte(w, b);
        if (b == 0xFFu) jw_byte(w, 0x00u); /* JPEG byte-stuffing */
    }
}

static void jw_flush_bits(JpegWriter *w) {
    if (w->bitcnt > 0) {
        jw_bits(w, (1u << (8 - w->bitcnt)) - 1u, 8 - w->bitcnt);
    }
}

static const uint8_t k_zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

static const uint8_t k_std_luma_qt[64] = {
    16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55,
    14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
    18, 22, 37, 56, 68,109,103, 77, 24, 35, 55, 64, 81,104,113, 92,
    49, 64, 78, 87,103,121,120,101, 72, 92, 95, 98,112,100,103, 99
};

static const uint8_t k_std_chroma_qt[64] = {
    17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99
};

static const uint8_t k_dc_luma_bits[16]   = {0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0};
static const uint8_t k_dc_luma_vals[12]   = {0,1,2,3,4,5,6,7,8,9,10,11};
static const uint8_t k_dc_chroma_bits[16] = {0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0};
static const uint8_t k_dc_chroma_vals[12] = {0,1,2,3,4,5,6,7,8,9,10,11};

static const uint8_t k_ac_luma_bits[16] = {0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,125};
static const uint8_t k_ac_luma_vals[162] = {
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
    0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
    0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
    0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
    0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
    0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
    0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
    0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
    0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
    0xf9,0xfa
};

static const uint8_t k_ac_chroma_bits[16] = {0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,119};
static const uint8_t k_ac_chroma_vals[162] = {
    0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
    0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
    0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
    0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
    0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
    0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
    0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
    0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
    0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
    0xf9,0xfa
};

typedef struct {
    uint16_t code[256];
    uint8_t  size[256];
} JpegHuffTable;

static void build_huff(const uint8_t bits[16], const uint8_t *vals, JpegHuffTable *ht) {
    memset(ht, 0, sizeof(*ht));
    uint16_t code = 0u;
    size_t idx = 0u;
    for (int len = 1; len <= 16; len++) {
        for (int i = 0; i < bits[len - 1]; i++) {
            uint8_t sym = vals[idx++];
            ht->code[sym] = code++;
            ht->size[sym] = (uint8_t)len;
        }
        code <<= 1;
    }
}

static void jw_write_dht(JpegWriter *w, uint8_t tc_th, const uint8_t bits[16], const uint8_t *vals, size_t nvals) {
    jw_byte(w, 0xFFu); jw_byte(w, 0xC4u);
    jw_u16(w, (uint16_t)(2u + 1u + 16u + nvals));
    jw_byte(w, tc_th);
    for (int i = 0; i < 16; i++) jw_byte(w, bits[i]);
    for (size_t i = 0u; i < nvals; i++) jw_byte(w, vals[i]);
}

static void jpeg_dct_block(const float in[64], float out[64]) {
    static const float k_cos[8][8] = {
        { 1.000000f,  1.000000f,  1.000000f,  1.000000f,  1.000000f,  1.000000f,  1.000000f,  1.000000f},
        { 0.980785f,  0.831470f,  0.555570f,  0.195090f, -0.195090f, -0.555570f, -0.831470f, -0.980785f},
        { 0.923880f,  0.382683f, -0.382683f, -0.923880f, -0.923880f, -0.382683f,  0.382683f,  0.923880f},
        { 0.831470f, -0.195090f, -0.980785f, -0.555570f,  0.555570f,  0.980785f,  0.195090f, -0.831470f},
        { 0.707107f, -0.707107f, -0.707107f,  0.707107f,  0.707107f, -0.707107f, -0.707107f,  0.707107f},
        { 0.555570f, -0.980785f,  0.195090f,  0.831470f, -0.831470f, -0.195090f,  0.980785f, -0.555570f},
        { 0.382683f, -0.923880f,  0.923880f, -0.382683f, -0.382683f,  0.923880f, -0.923880f,  0.382683f},
        { 0.195090f, -0.555570f,  0.831470f, -0.980785f,  0.980785f, -0.831470f,  0.555570f, -0.195090f}
    };
    float tmp[64];
    for (int y = 0; y < 8; y++) {
        for (int u = 0; u < 8; u++) {
            float sum = 0.0f;
            for (int x = 0; x < 8; x++) sum += in[y * 8 + x] * k_cos[u][x];
            tmp[y * 8 + u] = sum * (u == 0 ? 0.35355339f : 0.5f);
        }
    }
    for (int u = 0; u < 8; u++) {
        for (int v = 0; v < 8; v++) {
            float sum = 0.0f;
            for (int y = 0; y < 8; y++) sum += tmp[y * 8 + u] * k_cos[v][y];
            out[v * 8 + u] = sum * (v == 0 ? 0.35355339f : 0.5f);
        }
    }
}

static int jpeg_bit_len(int v) {
    int a = (v < 0) ? -v : v;
    int bits = 0;
    while (a > 0) { bits++; a >>= 1; }
    return bits;
}

static void jpeg_encode_du(JpegWriter *w, const float block[64], const uint8_t qt[64],
                           int *prev_dc, const JpegHuffTable *dc_ht, const JpegHuffTable *ac_ht) {
    float dct[64];
    jpeg_dct_block(block, dct);
    int zz[64];
    for (int i = 0; i < 64; i++) {
        float v = dct[k_zigzag[i]] / (float)qt[i];
        zz[i] = (int)(v >= 0.0f ? (v + 0.5f) : (v - 0.5f));
    }

    int diff = zz[0] - *prev_dc;
    *prev_dc = zz[0];
    int s = jpeg_bit_len(diff);
    if (s > 11) s = 11;
    jw_bits(w, dc_ht->code[s], dc_ht->size[s]);
    if (s > 0) {
        uint32_t mag = (diff < 0) ? (uint32_t)(diff + ((1 << s) - 1)) : (uint32_t)diff;
        jw_bits(w, mag, s);
    }

    int last_nz = 63;
    while (last_nz > 0 && zz[last_nz] == 0) last_nz--;
    int zrun = 0;
    for (int i = 1; i <= last_nz; i++) {
        if (zz[i] == 0) {
            zrun++;
            if (zrun == 16) {
                jw_bits(w, ac_ht->code[0xF0], ac_ht->size[0xF0]);
                zrun = 0;
            }
        } else {
            int ac = zz[i];
            int as = jpeg_bit_len(ac);
            if (as > 10) as = 10;
            uint8_t sym = (uint8_t)((zrun << 4) | as);
            jw_bits(w, ac_ht->code[sym], ac_ht->size[sym]);
            uint32_t mag = (ac < 0) ? (uint32_t)(ac + ((1 << as) - 1)) : (uint32_t)ac;
            jw_bits(w, mag, as);
            zrun = 0;
        }
    }
    if (last_nz < 63) {
        jw_bits(w, ac_ht->code[0x00], ac_ht->size[0x00]); /* EOB */
    }
}

bool rosie_jpeg_encode_rgb(const uint8_t *rgb,
                           int            width,
                           int            height,
                           int            quality,
                           uint8_t      **out_bytes,
                           size_t        *out_len) {
    if (!rgb || width <= 0 || height <= 0 || width > 8192 || height > 8192 || !out_bytes || !out_len) {
        return false;
    }
    *out_bytes = NULL;
    *out_len   = 0u;
    if (quality < 10) quality = 10;
    if (quality > 98) quality = 98;
    int scale = (quality < 50) ? (5000 / quality) : (200 - quality * 2);

    uint8_t qy[64], qc[64];
    for (int i = 0; i < 64; i++) {
        int vy = ((int)k_std_luma_qt[k_zigzag[i]] * scale + 50) / 100;
        int vc = ((int)k_std_chroma_qt[k_zigzag[i]] * scale + 50) / 100;
        qy[i] = (uint8_t)(vy < 1 ? 1 : (vy > 255 ? 255 : vy));
        qc[i] = (uint8_t)(vc < 1 ? 1 : (vc > 255 ? 255 : vc));
    }

    JpegHuffTable dc_y, dc_c, ac_y, ac_c;
    build_huff(k_dc_luma_bits,   k_dc_luma_vals,   &dc_y);
    build_huff(k_dc_chroma_bits, k_dc_chroma_vals, &dc_c);
    build_huff(k_ac_luma_bits,   k_ac_luma_vals,   &ac_y);
    build_huff(k_ac_chroma_bits, k_ac_chroma_vals, &ac_c);

    JpegWriter w;
    memset(&w, 0, sizeof(w));
    if (!jw_reserve(&w, 32768u)) return false;

    /* SOI + APP0 (JFIF) */
    jw_byte(&w, 0xFFu); jw_byte(&w, 0xD8u);
    jw_byte(&w, 0xFFu); jw_byte(&w, 0xE0u); jw_u16(&w, 16u);
    jw_byte(&w, 'J'); jw_byte(&w, 'F'); jw_byte(&w, 'I'); jw_byte(&w, 'F'); jw_byte(&w, 0);
    jw_byte(&w, 1); jw_byte(&w, 1); jw_byte(&w, 0); jw_u16(&w, 1u); jw_u16(&w, 1u); jw_byte(&w, 0); jw_byte(&w, 0);

    /* DQT (Luma=0, Chroma=1) */
    jw_byte(&w, 0xFFu); jw_byte(&w, 0xDBu); jw_u16(&w, 67u); jw_byte(&w, 0x00u);
    for (int i = 0; i < 64; i++) jw_byte(&w, qy[i]);
    jw_byte(&w, 0xFFu); jw_byte(&w, 0xDBu); jw_u16(&w, 67u); jw_byte(&w, 0x01u);
    for (int i = 0; i < 64; i++) jw_byte(&w, qc[i]);

    /* SOF0 (Baseline 8-bit 3-component 4:4:4) */
    jw_byte(&w, 0xFFu); jw_byte(&w, 0xC0u); jw_u16(&w, 17u);
    jw_byte(&w, 8u);
    jw_u16(&w, (uint16_t)height);
    jw_u16(&w, (uint16_t)width);
    jw_byte(&w, 3u);
    jw_byte(&w, 1u); jw_byte(&w, 0x11u); jw_byte(&w, 0u);
    jw_byte(&w, 2u); jw_byte(&w, 0x11u); jw_byte(&w, 1u);
    jw_byte(&w, 3u); jw_byte(&w, 0x11u); jw_byte(&w, 1u);

    /* DHT */
    jw_write_dht(&w, 0x00u, k_dc_luma_bits,   k_dc_luma_vals,   12u);
    jw_write_dht(&w, 0x10u, k_ac_luma_bits,   k_ac_luma_vals,   162u);
    jw_write_dht(&w, 0x01u, k_dc_chroma_bits, k_dc_chroma_vals, 12u);
    jw_write_dht(&w, 0x11u, k_ac_chroma_bits, k_ac_chroma_vals, 162u);

    /* SOS */
    jw_byte(&w, 0xFFu); jw_byte(&w, 0xDAu); jw_u16(&w, 12u);
    jw_byte(&w, 3u);
    jw_byte(&w, 1u); jw_byte(&w, 0x00u);
    jw_byte(&w, 2u); jw_byte(&w, 0x11u);
    jw_byte(&w, 3u); jw_byte(&w, 0x11u);
    jw_byte(&w, 0u); jw_byte(&w, 63u); jw_byte(&w, 0u);

    int prev_y = 0, prev_cb = 0, prev_cr = 0;
    float by[64], bcb[64], bcr[64];
    for (int my = 0; my < height; my += 8) {
        for (int mx = 0; mx < width; mx += 8) {
            for (int dy = 0; dy < 8; dy++) {
                int sy = (my + dy < height) ? (my + dy) : (height - 1);
                for (int dx = 0; dx < 8; dx++) {
                    int sx = (mx + dx < width) ? (mx + dx) : (width - 1);
                    const uint8_t *px = rgb + ((size_t)sy * (size_t)width + (size_t)sx) * 3u;
                    float r = (float)px[0], g = (float)px[1], b = (float)px[2];
                    int k = dy * 8 + dx;
                    by[k]  =  0.29900f * r + 0.58700f * g + 0.11400f * b - 128.0f;
                    bcb[k] = -0.16874f * r - 0.33126f * g + 0.50000f * b;
                    bcr[k] =  0.50000f * r - 0.41869f * g - 0.08131f * b;
                }
            }
            jpeg_encode_du(&w, by,  qy, &prev_y,  &dc_y, &ac_y);
            jpeg_encode_du(&w, bcb, qc, &prev_cb, &dc_c, &ac_c);
            jpeg_encode_du(&w, bcr, qc, &prev_cr, &dc_c, &ac_c);
        }
    }
    jw_flush_bits(&w);
    jw_byte(&w, 0xFFu); jw_byte(&w, 0xD9u); /* EOI */

    *out_bytes = w.buf;
    *out_len   = w.len;
    return true;
}

static uint8_t *downscale_rgb_if_needed(const uint8_t *rgb, int w, int h, int max_dim,
                                        int *out_w, int *out_h) {
    if (!rgb || w <= 0 || h <= 0) return NULL;
    if (max_dim <= 0 || (w <= max_dim && h <= max_dim)) {
        *out_w = w;
        *out_h = h;
        return NULL; /* Use original buffer directly */
    }
    double scale = (w >= h) ? ((double)max_dim / (double)w) : ((double)max_dim / (double)h);
    int nw = (int)(w * scale + 0.5);
    int nh = (int)(h * scale + 0.5);
    if (nw < 16) nw = 16;
    if (nh < 16) nh = 16;
    uint8_t *dst = (uint8_t *)malloc((size_t)nw * (size_t)nh * 3u);
    if (!dst) { *out_w = w; *out_h = h; return NULL; }
    for (int y = 0; y < nh; y++) {
        int sy = (int)(((int64_t)y * h) / nh);
        if (sy >= h) sy = h - 1;
        for (int x = 0; x < nw; x++) {
            int sx = (int)(((int64_t)x * w) / nw);
            if (sx >= w) sx = w - 1;
            const uint8_t *sp = rgb + ((size_t)sy * (size_t)w + (size_t)sx) * 3u;
            uint8_t *dp = dst + ((size_t)y * (size_t)nw + (size_t)x) * 3u;
            dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2];
        }
    }
    *out_w = nw;
    *out_h = nh;
    return dst;
}

void rosie_infer_to_norm1000(RosieCoordSpace cs,
                             double          raw_x,
                             double          raw_y,
                             int             img_w,
                             int             img_h,
                             int            *out_x1000,
                             int            *out_y1000) {
    double nx = raw_x, ny = raw_y;
    if (cs == ROSIE_COORD_NORM_1) {
        nx = raw_x * 1000.0;
        ny = raw_y * 1000.0;
    } else if (cs == ROSIE_COORD_PIXELS) {
        nx = (img_w > 0) ? (raw_x * 1000.0 / (double)img_w) : raw_x;
        ny = (img_h > 0) ? (raw_y * 1000.0 / (double)img_h) : raw_y;
    }
    int ix = (int)(nx + 0.5);
    int iy = (int)(ny + 0.5);
    if (ix < 0) ix = 0; else if (ix > 1000) ix = 1000;
    if (iy < 0) iy = 0; else if (iy > 1000) iy = 1000;
    if (out_x1000) *out_x1000 = ix;
    if (out_y1000) *out_y1000 = iy;
}

/* =========================================================================
 * 2. Universal `<think>...</think>` Stream Splitter (Handles Arbitrary Chunk Splits)
 * ========================================================================= */

void rosie_think_stream_init(RosieThinkStream *ts,
                             RosieStr         *text_out,
                             RosieStr         *think_out,
                             RosieInferTextCb  on_text,
                             RosieInferThinkCb on_think,
                             void             *cb_ud) {
    if (!ts) return;
    memset(ts, 0, sizeof(*ts));
    ts->text_out  = text_out;
    ts->think_out = think_out;
    ts->on_text   = on_text;
    ts->on_think  = on_think;
    ts->cb_ud     = cb_ud;
}

static void ts_emit_text(RosieThinkStream *ts, const char *s, size_t len) {
    if (!s || len == 0u) return;
    /* Trim leading whitespace immediately after </think> before first visible token */
    if (!ts->emitted_visible) {
        while (len > 0u && (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t')) { s++; len--; }
        if (len == 0u) return;
        ts->emitted_visible = true;
    }
    if (ts->text_out) rosie_str_append_len(ts->text_out, s, len);
    if (ts->on_text) {
        char *tmp = (char *)malloc(len + 1u);
        if (tmp) {
            memcpy(tmp, s, len);
            tmp[len] = '\0';
            ts->on_text(tmp, ts->cb_ud);
            free(tmp);
        }
    }
}

static void ts_emit_think(RosieThinkStream *ts, const char *s, size_t len) {
    if (!s || len == 0u) return;
    if (ts->think_out) rosie_str_append_len(ts->think_out, s, len);
    if (ts->on_think) {
        char *tmp = (char *)malloc(len + 1u);
        if (tmp) {
            memcpy(tmp, s, len);
            tmp[len] = '\0';
            ts->on_think(tmp, ts->cb_ud);
            free(tmp);
        }
    }
}

static bool str_is_prefix_ci(const char *buf, size_t len, const char *tag) {
    size_t tlen = strlen(tag);
    if (len == 0u || len > tlen) return false;
    for (size_t i = 0u; i < len; i++) {
        if (tolower((unsigned char)buf[i]) != tolower((unsigned char)tag[i])) return false;
    }
    return true;
}

void rosie_think_stream_feed(RosieThinkStream *ts, const char *chunk, size_t len) {
    if (!ts || !chunk || len == 0u) return;
    static const char *k_open  = "<think>";
    static const char *k_close = "</think>";

    for (size_t i = 0u; i < len; i++) {
        char c = chunk[i];
        const char *target = ts->in_think ? k_close : k_open;
        size_t tlen = strlen(target);

        if (ts->hold_len > 0u || c == '<') {
            if (ts->hold_len < sizeof(ts->hold) - 1u) {
                ts->hold[ts->hold_len++] = c;
                ts->hold[ts->hold_len]   = '\0';
            }
            if (str_is_prefix_ci(ts->hold, ts->hold_len, target)) {
                if (ts->hold_len == tlen) {
                    ts->in_think = !ts->in_think;
                    ts->hold_len = 0u;
                }
            } else {
                /* Not the tag — emit held bytes cleanly */
                if (ts->in_think) ts_emit_think(ts, ts->hold, ts->hold_len);
                else ts_emit_text(ts, ts->hold, ts->hold_len);
                ts->hold_len = 0u;
            }
        } else {
            if (ts->in_think) ts_emit_think(ts, &c, 1u);
            else ts_emit_text(ts, &c, 1u);
        }
    }
}

void rosie_think_stream_flush(RosieThinkStream *ts) {
    if (!ts || ts->hold_len == 0u) return;
    if (ts->in_think) ts_emit_think(ts, ts->hold, ts->hold_len);
    else ts_emit_text(ts, ts->hold, ts->hold_len);
    ts->hold_len = 0u;
}

/* =========================================================================
 * 3. Result & Router Lifecycle + Circuit Breaker
 * ========================================================================= */

void rosie_infer_result_init(RosieInferResult *r) {
    if (!r) return;
    memset(r, 0, sizeof(*r));
    rosie_str_init(&r->text, 0u);
    rosie_str_init(&r->thinking, 0u);
}

void rosie_infer_result_clear(RosieInferResult *r) {
    if (!r) return;
    rosie_str_clear(&r->text);
    rosie_str_clear(&r->thinking);
    memset(r, 0, sizeof(*r));
}

void rosie_infer_router_init(RosieInferRouter   *rt,
                             RosieHttpTransport *http_opt,
                             RosieLocalInferFn   local_fn,
                             void               *local_ud) {
    if (!rt) return;
    memset(rt, 0, sizeof(*rt));
    rosie_mutex_init(&rt->mu);
    rosie_model_registry_init(&rt->reg);
    if (http_opt) {
        rt->http      = http_opt;
        rt->owns_http = false;
    } else {
        rt->http      = rosie_http_transport_native_new();
        rt->owns_http = true;
    }
    rt->local_fn = local_fn;
    rt->local_ud = local_ud;
}

void rosie_infer_router_clear(RosieInferRouter *rt) {
    if (!rt) return;
    if (rt->owns_http && rt->http) {
        rosie_http_transport_free(rt->http);
    }
    rt->http = NULL;
    rosie_mutex_destroy(&rt->mu);
}

static bool breaker_is_open(RosieInferRouter *rt, const char *prov_id) {
    int64_t now = rosie_time_monotonic_us();
    rosie_mutex_lock(&rt->mu);
    for (size_t i = 0u; i < rt->breaker_count; i++) {
        if (rosie_str_ieq(rt->breakers[i].provider_id, prov_id)) {
            bool open = (rt->breakers[i].open_until_us > now);
            rosie_mutex_unlock(&rt->mu);
            return open;
        }
    }
    rosie_mutex_unlock(&rt->mu);
    return false;
}

static void breaker_record(RosieInferRouter *rt, const char *prov_id, bool success) {
    int64_t now = rosie_time_monotonic_us();
    rosie_mutex_lock(&rt->mu);
    RosieCircuitSlot *slot = NULL;
    for (size_t i = 0u; i < rt->breaker_count; i++) {
        if (rosie_str_ieq(rt->breakers[i].provider_id, prov_id)) {
            slot = &rt->breakers[i];
            break;
        }
    }
    if (!slot && rt->breaker_count < ROSIE_MAX_PROVIDERS) {
        slot = &rt->breakers[rt->breaker_count++];
        memset(slot, 0, sizeof(*slot));
        rosie_strlcpy(slot->provider_id, prov_id, sizeof(slot->provider_id));
    }
    if (slot) {
        if (success) {
            slot->consec_failures = 0;
            slot->open_until_us   = 0;
        } else {
            slot->consec_failures++;
            if (slot->consec_failures >= 3) {
                slot->open_until_us = now + 30000000LL; /* 30s cooldown */
            }
        }
    }
    rosie_mutex_unlock(&rt->mu);
}

/* =========================================================================
 * 4. Wire Request Builders (OpenAI-Compat, Anthropic, Gemini)
 * ========================================================================= */

static void append_float_json(RosieStr *sb, double v) {
    bool neg = (v < 0.0);
    double av = neg ? -v : v;
    long long scaled = (long long)(av * 1000.0 + 0.5);
    rosie_str_append_fmt(sb, "%s%lld.%03lld", neg ? "-" : "", scaled / 1000LL, scaled % 1000LL);
}

static void append_extra_params_merged(RosieStr *sb, const char *extra_json) {
    if (!extra_json || !extra_json[0]) return;
    const char *p = extra_json;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '{') return;
    p++;
    const char *end = extra_json + strlen(extra_json);
    while (end > p && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) end--;
    if (end <= p || end[-1] != '}') return;
    end--;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p >= end) return;
    rosie_str_append_char(sb, ',');
    rosie_str_append_len(sb, p, (size_t)(end - p));
}

static void build_url_join(const char *base, const char *suffix, char *out, size_t cap) {
    if (!base || !*base) { out[0] = '\0'; return; }
    size_t blen = strlen(base);
    while (blen > 0u && base[blen - 1u] == '/') blen--;
    /* If user already pasted full endpoint ending in suffix, don't double it */
    size_t slen = strlen(suffix);
    if (blen >= slen && strncmp(base + blen - slen, suffix, slen) == 0) {
        snprintf(out, cap, "%.*s", (int)blen, base);
        return;
    }
    snprintf(out, cap, "%.*s%s", (int)blen, base, suffix);
}

static bool encode_req_image_b64(const RosieInferImage *img, const RosieModelSpec *m,
                                 RosieStr *b64_out, int *sent_w, int *sent_h) {
    if (!img || !img->rgb || img->width <= 0 || img->height <= 0) return false;
    int max_dim = (m && m->image_max_dim >= 256) ? m->image_max_dim : 1280;
    int qual    = (m && m->image_jpeg_quality >= 30) ? m->image_jpeg_quality : 80;
    int dw = img->width, dh = img->height;
    uint8_t *scaled = downscale_rgb_if_needed(img->rgb, img->width, img->height, max_dim, &dw, &dh);
    uint8_t *jpeg = NULL;
    size_t jlen = 0u;
    bool ok = rosie_jpeg_encode_rgb(scaled ? scaled : img->rgb, dw, dh, qual, &jpeg, &jlen);
    free(scaled);
    if (!ok || !jpeg) { free(jpeg); return false; }
    ok = rosie_base64_encode_str(jpeg, jlen, b64_out);
    free(jpeg);
    if (sent_w) *sent_w = dw;
    if (sent_h) *sent_h = dh;
    return ok;
}

static void build_openai_body(const RosieModelSpec    *m,
                              const RosieInferRequest *req,
                              RosieThinkingMode        eff_think,
                              float                    eff_temp,
                              int                      eff_max_tok,
                              const char              *img_b64_opt,
                              RosieStr                *body) {
    uint32_t caps = rosie_model_effective_caps(m);
    rosie_str_append(body, "{\"model\":\"");
    rosie_json_append_escaped(body, m->model_id);
    rosie_str_append_char(body, '"');

    if (req->stream) rosie_str_append(body, ",\"stream\":true");
    if (eff_max_tok > 0) rosie_str_append_fmt(body, ",\"max_tokens\":%d", eff_max_tok);

    /* Thinking wire emission */
    bool think_on = ((caps & ROSIE_MCAP_THINKING) != 0u && eff_think != ROSIE_THINK_OFF);
    if ((caps & ROSIE_MCAP_THINKING) != 0u && m->thinking_wire != ROSIE_TWIRE_NONE) {
        if (m->thinking_wire == ROSIE_TWIRE_QWEN_ENABLE) {
            if ((m->unsupported_params & ROSIE_UPARAM_ENABLE_THINKING) == 0u) {
                rosie_str_append_fmt(body, ",\"chat_template_kwargs\":{\"enable_thinking\":%s}",
                                     think_on ? "true" : "false");
            }
        } else if ((m->unsupported_params & ROSIE_UPARAM_REASONING_EFFORT) == 0u) {
            const char *eff = (eff_think == ROSIE_THINK_OFF)    ? "none"
                            : (eff_think == ROSIE_THINK_LOW)    ? "low"
                            : (eff_think == ROSIE_THINK_MEDIUM) ? "medium"
                            : (eff_think == ROSIE_THINK_HIGH)   ? "high" : NULL;
            if (eff) {
                rosie_str_append_fmt(body, ",\"reasoning_effort\":\"%s\"", eff);
            }
        }
    }

    /* Temperature & Top-P (respecting reasoning exclusion + learned 400 rejections!) */
    bool forbid_temp = ((m->unsupported_params & ROSIE_UPARAM_TEMPERATURE) != 0u) ||
                       (m->thinking_forbids_temp && think_on);
    if (!forbid_temp && eff_temp >= 0.0f) {
        rosie_str_append(body, ",\"temperature\":");
        append_float_json(body, (double)eff_temp);
    }
    if (m->top_p > 0.0f && (m->unsupported_params & ROSIE_UPARAM_TOP_P) == 0u && !forbid_temp) {
        rosie_str_append(body, ",\"top_p\":");
        append_float_json(body, (double)m->top_p);
    }
    if (m->seed >= 0 && (m->unsupported_params & ROSIE_UPARAM_SEED) == 0u) {
        rosie_str_append_fmt(body, ",\"seed\":%d", m->seed);
    }
    if (req->want_json && (caps & ROSIE_MCAP_JSON_MODE) != 0u &&
        (m->unsupported_params & ROSIE_UPARAM_JSON_FORMAT) == 0u) {
        rosie_str_append(body, ",\"response_format\":{\"type\":\"json_object\"}");
    }

    /* Messages array */
    rosie_str_append(body, ",\"messages\":[");
    bool need_comma = false;
    if (req->system_prompt && req->system_prompt[0]) {
        rosie_str_append(body, "{\"role\":\"system\",\"content\":\"");
        rosie_json_append_escaped(body, req->system_prompt);
        rosie_str_append(body, "\"}");
        need_comma = true;
    }

    if (req->messages && req->message_count > 0u) {
        for (size_t i = 0u; i < req->message_count; i++) {
            if (need_comma) rosie_str_append_char(body, ',');
            need_comma = true;
            bool attach_img = (img_b64_opt && img_b64_opt[0] && i + 1u == req->message_count);
            rosie_str_append(body, "{\"role\":\"");
            rosie_json_append_escaped(body, req->messages[i].role ? req->messages[i].role : "user");
            if (attach_img) {
                const char *det = (m->image_detail == ROSIE_IMGDETAIL_LOW) ? "low"
                                : (m->image_detail == ROSIE_IMGDETAIL_HIGH) ? "high" : "auto";
                rosie_str_append(body, "\",\"content\":[{\"type\":\"text\",\"text\":\"");
                rosie_json_append_escaped(body, req->messages[i].content ? req->messages[i].content : "");
                rosie_str_append(body, "\"},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/jpeg;base64,");
                rosie_str_append(body, img_b64_opt);
                rosie_str_append_fmt(body, "\",\"detail\":\"%s\"}}]}", det);
            } else {
                rosie_str_append(body, "\",\"content\":\"");
                rosie_json_append_escaped(body, req->messages[i].content ? req->messages[i].content : "");
                rosie_str_append(body, "\"}");
            }
        }
    } else {
        if (need_comma) rosie_str_append_char(body, ',');
        if (img_b64_opt && img_b64_opt[0]) {
            const char *det = (m->image_detail == ROSIE_IMGDETAIL_LOW) ? "low"
                            : (m->image_detail == ROSIE_IMGDETAIL_HIGH) ? "high" : "auto";
            rosie_str_append(body, "{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"");
            rosie_json_append_escaped(body, req->user_prompt ? req->user_prompt : "");
            rosie_str_append(body, "\"},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/jpeg;base64,");
            rosie_str_append(body, img_b64_opt);
            rosie_str_append_fmt(body, "\",\"detail\":\"%s\"}}]}", det);
        } else {
            rosie_str_append(body, "{\"role\":\"user\",\"content\":\"");
            rosie_json_append_escaped(body, req->user_prompt ? req->user_prompt : "");
            rosie_str_append(body, "\"}");
        }
    }
    rosie_str_append_char(body, ']');
    append_extra_params_merged(body, m->extra_params_json);
    rosie_str_append_char(body, '}');
}

static void build_anthropic_body(const RosieModelSpec    *m,
                                 const RosieInferRequest *req,
                                 RosieThinkingMode        eff_think,
                                 float                    eff_temp,
                                 int                      eff_max_tok,
                                 const char              *img_b64_opt,
                                 RosieStr                *body) {
    uint32_t caps = rosie_model_effective_caps(m);
    bool think_on = ((caps & ROSIE_MCAP_THINKING) != 0u && eff_think != ROSIE_THINK_OFF && eff_think != ROSIE_THINK_AUTO);
    int budget = (m->thinking_budget >= 1024) ? m->thinking_budget
               : (eff_think == ROSIE_THINK_HIGH ? 8192 : (eff_think == ROSIE_THINK_MEDIUM ? 4096 : 1536));
    int max_tok = (eff_max_tok > 0) ? eff_max_tok : 1024;
    if (think_on && max_tok <= budget) max_tok = budget + 1024;

    rosie_str_append(body, "{\"model\":\"");
    rosie_json_append_escaped(body, m->model_id);
    rosie_str_append_fmt(body, "\",\"max_tokens\":%d", max_tok);
    if (req->stream) rosie_str_append(body, ",\"stream\":true");
    if (req->system_prompt && req->system_prompt[0]) {
        rosie_str_append(body, ",\"system\":\"");
        rosie_json_append_escaped(body, req->system_prompt);
        rosie_str_append_char(body, '"');
    }
    if (think_on) {
        rosie_str_append_fmt(body, ",\"thinking\":{\"type\":\"enabled\",\"budget_tokens\":%d}", budget);
    } else if (eff_temp >= 0.0f && (m->unsupported_params & ROSIE_UPARAM_TEMPERATURE) == 0u) {
        rosie_str_append(body, ",\"temperature\":");
        append_float_json(body, (double)eff_temp);
    }

    rosie_str_append(body, ",\"messages\":[");
    if (req->messages && req->message_count > 0u) {
        for (size_t i = 0u; i < req->message_count; i++) {
            if (i > 0u) rosie_str_append_char(body, ',');
            bool attach_img = (img_b64_opt && img_b64_opt[0] && i + 1u == req->message_count);
            rosie_str_append(body, "{\"role\":\"");
            rosie_json_append_escaped(body, req->messages[i].role ? req->messages[i].role : "user");
            if (attach_img) {
                rosie_str_append(body, "\",\"content\":[{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":\"image/jpeg\",\"data\":\"");
                rosie_str_append(body, img_b64_opt);
                rosie_str_append(body, "\"}},{\"type\":\"text\",\"text\":\"");
                rosie_json_append_escaped(body, req->messages[i].content ? req->messages[i].content : "");
                rosie_str_append(body, "\"}]}");
            } else {
                rosie_str_append(body, "\",\"content\":\"");
                rosie_json_append_escaped(body, req->messages[i].content ? req->messages[i].content : "");
                rosie_str_append(body, "\"}");
            }
        }
    } else {
        if (img_b64_opt && img_b64_opt[0]) {
            rosie_str_append(body, "{\"role\":\"user\",\"content\":[{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":\"image/jpeg\",\"data\":\"");
            rosie_str_append(body, img_b64_opt);
            rosie_str_append(body, "\"}},{\"type\":\"text\",\"text\":\"");
            rosie_json_append_escaped(body, req->user_prompt ? req->user_prompt : "");
            rosie_str_append(body, "\"}]}");
        } else {
            rosie_str_append(body, "{\"role\":\"user\",\"content\":\"");
            rosie_json_append_escaped(body, req->user_prompt ? req->user_prompt : "");
            rosie_str_append(body, "\"}");
        }
    }
    rosie_str_append_char(body, ']');
    append_extra_params_merged(body, m->extra_params_json);
    rosie_str_append_char(body, '}');
}

static void build_gemini_body(const RosieModelSpec    *m,
                              const RosieInferRequest *req,
                              RosieThinkingMode        eff_think,
                              float                    eff_temp,
                              int                      eff_max_tok,
                              const char              *img_b64_opt,
                              RosieStr                *body) {
    uint32_t caps = rosie_model_effective_caps(m);
    rosie_str_append_char(body, '{');
    bool first = true;
    if (req->system_prompt && req->system_prompt[0]) {
        first = false;
        rosie_str_append(body, "\"systemInstruction\":{\"parts\":[{\"text\":\"");
        rosie_json_append_escaped(body, req->system_prompt);
        rosie_str_append(body, "\"}]}");
    }
    if (!first) rosie_str_append_char(body, ',');
    rosie_str_append(body, "\"contents\":[");
    if (req->messages && req->message_count > 0u) {
        for (size_t i = 0u; i < req->message_count; i++) {
            if (i > 0u) rosie_str_append_char(body, ',');
            const char *grole = (req->messages[i].role && rosie_str_ieq(req->messages[i].role, "assistant")) ? "model" : "user";
            bool attach_img = (img_b64_opt && img_b64_opt[0] && i + 1u == req->message_count);
            rosie_str_append_fmt(body, "{\"role\":\"%s\",\"parts\":[", grole);
            if (attach_img) {
                rosie_str_append(body, "{\"inlineData\":{\"mimeType\":\"image/jpeg\",\"data\":\"");
                rosie_str_append(body, img_b64_opt);
                rosie_str_append(body, "\"}},");
            }
            rosie_str_append(body, "{\"text\":\"");
            rosie_json_append_escaped(body, req->messages[i].content ? req->messages[i].content : "");
            rosie_str_append(body, "\"}]}");
        }
    } else {
        rosie_str_append(body, "{\"role\":\"user\",\"parts\":[");
        if (img_b64_opt && img_b64_opt[0]) {
            rosie_str_append(body, "{\"inlineData\":{\"mimeType\":\"image/jpeg\",\"data\":\"");
            rosie_str_append(body, img_b64_opt);
            rosie_str_append(body, "\"}},");
        }
        rosie_str_append(body, "{\"text\":\"");
        rosie_json_append_escaped(body, req->user_prompt ? req->user_prompt : "");
        rosie_str_append(body, "\"}]}");
    }
    rosie_str_append(body, "],\"generationConfig\":{");
    bool gf = true;
    if (eff_temp >= 0.0f && (m->unsupported_params & ROSIE_UPARAM_TEMPERATURE) == 0u) {
        gf = false;
        rosie_str_append(body, "\"temperature\":");
        append_float_json(body, (double)eff_temp);
    }
    if (eff_max_tok > 0) {
        if (!gf) rosie_str_append_char(body, ',');
        gf = false;
        rosie_str_append_fmt(body, "\"maxOutputTokens\":%d", eff_max_tok);
    }
    if (req->want_json && (caps & ROSIE_MCAP_JSON_MODE) != 0u) {
        if (!gf) rosie_str_append_char(body, ',');
        gf = false;
        rosie_str_append(body, "\"responseMimeType\":\"application/json\"");
    }
    if ((caps & ROSIE_MCAP_THINKING) != 0u && eff_think != ROSIE_THINK_AUTO) {
        int tb = (eff_think == ROSIE_THINK_OFF) ? 0
               : (m->thinking_budget > 0 ? m->thinking_budget
                  : (eff_think == ROSIE_THINK_HIGH ? 4096 : (eff_think == ROSIE_THINK_MEDIUM ? 2048 : 512)));
        if (!gf) rosie_str_append_char(body, ',');
        rosie_str_append_fmt(body, "\"thinkingConfig\":{\"thinkingBudget\":%d}", tb);
    }
    rosie_str_append_char(body, '}');
    append_extra_params_merged(body, m->extra_params_json);
    rosie_str_append_char(body, '}');
}

/* =========================================================================
 * 5. Zero-Copy SSE & Non-Streaming Response Parsers
 * ========================================================================= */

typedef struct {
    RosieProviderDriver driver;
    RosieStr            line_buf;
    RosieThinkStream    ts;
    bool                got_any_sse;
    RosieStr            raw_fallback; /* in case server ignored stream:true and returned plain JSON */
} SseParserState;

static void sse_handle_openai_json(SseParserState *sp, const char *json) {
    /* Extract delta.reasoning_content / delta.reasoning -> thinking stream (never spoken!) */
    const char *delta = strstr(json, "\"delta\"");
    const char *scope = delta ? strchr(delta, '{') : json;
    if (!scope) scope = json;

    char rbuf[4096];
    if (rosie_json_get_str(scope, "reasoning_content", rbuf, sizeof(rbuf)) ||
        rosie_json_get_str(scope, "reasoning", rbuf, sizeof(rbuf))) {
        if (rbuf[0]) ts_emit_think(&sp->ts, rbuf, strlen(rbuf));
    }
    char cbuf[8192];
    if (rosie_json_get_str(scope, "content", cbuf, sizeof(cbuf)) && cbuf[0]) {
        rosie_think_stream_feed(&sp->ts, cbuf, strlen(cbuf));
    }
}

static void sse_handle_anthropic_json(SseParserState *sp, const char *json) {
    char evtype[48] = "";
    (void)rosie_json_get_str(json, "type", evtype, sizeof(evtype));
    if (strcmp(evtype, "content_block_delta") != 0) return;
    const char *delta = strstr(json, "\"delta\"");
    if (!delta) return;
    const char *dobj = strchr(delta, '{');
    if (!dobj) return;
    char dtype[32] = "";
    (void)rosie_json_get_str(dobj, "type", dtype, sizeof(dtype));
    char buf[8192];
    if (strcmp(dtype, "thinking_delta") == 0) {
        if (rosie_json_get_str(dobj, "thinking", buf, sizeof(buf)) && buf[0]) {
            ts_emit_think(&sp->ts, buf, strlen(buf));
        }
    } else if (strcmp(dtype, "text_delta") == 0) {
        if (rosie_json_get_str(dobj, "text", buf, sizeof(buf)) && buf[0]) {
            rosie_think_stream_feed(&sp->ts, buf, strlen(buf));
        }
    }
}

static const char *infer_skip_json_obj(const char *p) {
    if (!p || *p != '{') return p;
    int depth = 0;
    bool in_str = false;
    for (; *p; p++) {
        if (*p == '"') {
            int bs = 0;
            for (const char *b = p - 1; b >= p - 64 && *b == '\\'; b--) bs++;
            if ((bs & 1) == 0) in_str = !in_str;
        } else if (!in_str) {
            if (*p == '{') depth++;
            else if (*p == '}') {
                depth--;
                if (depth == 0) return p + 1;
            }
        }
    }
    return p;
}

static void sse_handle_gemini_json(SseParserState *sp, const char *json) {
    const char *parts = strstr(json, "\"parts\"");
    if (!parts) return;
    const char *p = strchr(parts, '[');
    if (!p) return;
    p++;
    while (*p && *p != ']') {
        while (*p && *p != '{' && *p != ']') p++;
        if (*p != '{') break;
        const char *obj = p;
        const char *end = infer_skip_json_obj(obj);
        size_t olen = (size_t)(end - obj);
        if (olen < 2u || olen > 65536u) { p = end; continue; }
        char *slice = (char *)malloc(olen + 1u);
        if (!slice) break;
        memcpy(slice, obj, olen);
        slice[olen] = '\0';
        bool is_thought = false;
        (void)rosie_json_get_bool(slice, "thought", &is_thought);
        char tbuf[8192];
        if (rosie_json_get_str(slice, "text", tbuf, sizeof(tbuf)) && tbuf[0]) {
            if (is_thought) ts_emit_think(&sp->ts, tbuf, strlen(tbuf));
            else rosie_think_stream_feed(&sp->ts, tbuf, strlen(tbuf));
        }
        free(slice);
        p = end;
    }
}

static void sse_process_line(SseParserState *sp, const char *line) {
    if (strncmp(line, "data:", 5u) != 0) return;
    const char *js = line + 5;
    while (*js == ' ' || *js == '\t') js++;
    if (!*js || strcmp(js, "[DONE]") == 0) return;
    sp->got_any_sse = true;
    if (sp->driver == ROSIE_DRV_ANTHROPIC) sse_handle_anthropic_json(sp, js);
    else if (sp->driver == ROSIE_DRV_GEMINI) sse_handle_gemini_json(sp, js);
    else sse_handle_openai_json(sp, js);
}

static bool sse_on_chunk(const char *data, size_t len, void *ud) {
    SseParserState *sp = (SseParserState *)ud;
    if (!sp || !data || len == 0u) return true;
    if (!sp->got_any_sse && sp->raw_fallback.len + len <= 262144u) {
        rosie_str_append_len(&sp->raw_fallback, data, len);
    }
    rosie_str_append_len(&sp->line_buf, data, len);
    for (;;) {
        char *nl = sp->line_buf.data ? strchr(sp->line_buf.data, '\n') : NULL;
        if (!nl) break;
        size_t llen = (size_t)(nl - sp->line_buf.data);
        size_t clen = llen;
        if (clen > 0u && sp->line_buf.data[clen - 1u] == '\r') clen--;
        char *line = (char *)malloc(clen + 1u);
        if (line) {
            memcpy(line, sp->line_buf.data, clen);
            line[clen] = '\0';
            sse_process_line(sp, line);
            free(line);
        }
        size_t rem = sp->line_buf.len - (llen + 1u);
        memmove(sp->line_buf.data, nl + 1, rem);
        sp->line_buf.len = rem;
        sp->line_buf.data[rem] = '\0';
    }
    return true;
}

static void parse_non_stream_body(RosieProviderDriver drv, const char *json, RosieThinkStream *ts) {
    if (!json || !*json) return;
    if (drv == ROSIE_DRV_ANTHROPIC) {
        const char *content = strstr(json, "\"content\"");
        if (!content) return;
        const char *p = strchr(content, '[');
        if (!p) return;
        while ((p = strchr(p, '{')) != NULL) {
            char bt[32] = "", buf[16384] = "";
            (void)rosie_json_get_str(p, "type", bt, sizeof(bt));
            if (strcmp(bt, "thinking") == 0 && rosie_json_get_str(p, "thinking", buf, sizeof(buf))) {
                ts_emit_think(ts, buf, strlen(buf));
            } else if (strcmp(bt, "text") == 0 && rosie_json_get_str(p, "text", buf, sizeof(buf))) {
                rosie_think_stream_feed(ts, buf, strlen(buf));
            }
            p++;
        }
    } else if (drv == ROSIE_DRV_GEMINI) {
        SseParserState tmp;
        memset(&tmp, 0, sizeof(tmp));
        tmp.driver = ROSIE_DRV_GEMINI;
        tmp.ts     = *ts;
        sse_handle_gemini_json(&tmp, json);
        *ts = tmp.ts;
    } else {
        const char *msg = strstr(json, "\"message\"");
        const char *scope = msg ? strchr(msg, '{') : json;
        if (!scope) scope = json;
        char rbuf[8192] = "", cbuf[16384] = "";
        if (rosie_json_get_str(scope, "reasoning_content", rbuf, sizeof(rbuf)) ||
            rosie_json_get_str(scope, "reasoning", rbuf, sizeof(rbuf))) {
            if (rbuf[0]) ts_emit_think(ts, rbuf, strlen(rbuf));
        }
        if (rosie_json_get_str(scope, "content", cbuf, sizeof(cbuf)) && cbuf[0]) {
            rosie_think_stream_feed(ts, cbuf, strlen(cbuf));
        }
    }
}

/* =========================================================================
 * 6. HTTP 400 Auto-Downgrade Self-Healing Detector
 * ========================================================================= */

static uint32_t detect_rejected_param_bit(const char *err_body) {
    if (!err_body || !*err_body) return 0u;
    /* Lowercase scan for standard OpenAI/Cerebras/Groq/xAI/Anthropic 400 rejection messages */
    char low[1024];
    size_t n = strlen(err_body);
    if (n >= sizeof(low)) n = sizeof(low) - 1u;
    for (size_t i = 0u; i < n; i++) low[i] = (char)tolower((unsigned char)err_body[i]);
    low[n] = '\0';

    if (strstr(low, "reasoning_effort")) return ROSIE_UPARAM_REASONING_EFFORT;
    if (strstr(low, "chat_template_kwargs") || strstr(low, "enable_thinking")) return ROSIE_UPARAM_ENABLE_THINKING;
    if (strstr(low, "temperature")) return ROSIE_UPARAM_TEMPERATURE;
    if (strstr(low, "top_p")) return ROSIE_UPARAM_TOP_P;
    if (strstr(low, "response_format") || strstr(low, "json_object")) return ROSIE_UPARAM_JSON_FORMAT;
    if (strstr(low, "image_url") || strstr(low, "does not support image") || strstr(low, "multimodal")) {
        return ROSIE_UPARAM_VISION;
    }
    if (strstr(low, "seed")) return ROSIE_UPARAM_SEED;
    return 0u;
}

/* =========================================================================
 * 7. Single-Candidate Execution (Retries + Self-Healing + Circuit Breaker)
 * ========================================================================= */

static bool execute_remote_candidate(RosieInferRouter        *rt,
                                     RosieModelSpec          *m,
                                     const RosieProvider     *p,
                                     const RosieInferRequest *req,
                                     RosieThinkingMode        eff_think,
                                     float                    eff_temp,
                                     int                      eff_max_tok,
                                     RosieInferResult        *res) {
    if (!rt->http) {
        rosie_strlcpy(res->error, "HTTP transport unavailable", sizeof(res->error));
        return false;
    }

    char url[512];
    if (p->driver == ROSIE_DRV_ANTHROPIC) {
        build_url_join(p->base_url, "/messages", url, sizeof(url));
    } else if (p->driver == ROSIE_DRV_GEMINI) {
        char suf[256];
        snprintf(suf, sizeof(suf), "/models/%s:%s",
                 m->model_id, req->stream ? "streamGenerateContent?alt=sse" : "generateContent");
        build_url_join(p->base_url, suf, url, sizeof(url));
    } else {
        build_url_join(p->base_url, "/chat/completions", url, sizeof(url));
    }

    char key[256] = "";
    (void)rosie_provider_resolve_api_key(p, key, sizeof(key));

    /* Encode image once (reused cleanly across retries!) */
    RosieStr img_b64;
    rosie_str_init(&img_b64, 0u);
    int sw = 0, sh = 0;
    if (req->image && req->image->rgb && (rosie_model_effective_caps(m) & ROSIE_MCAP_VISION) != 0u) {
        (void)encode_req_image_b64(req->image, m, &img_b64, &sw, &sh);
        res->sent_img_w = sw;
        res->sent_img_h = sh;
    }
    res->coord_space = m->coord_space;

    char auth_hdr[320] = "";
    RosieHttpHeader hdrs[8];
    size_t nhdrs = 0u;
    hdrs[nhdrs++] = (RosieHttpHeader){ "Content-Type", "application/json" };
    if (req->stream) hdrs[nhdrs++] = (RosieHttpHeader){ "Accept", "text/event-stream" };
    if (p->driver == ROSIE_DRV_ANTHROPIC) {
        if (key[0]) hdrs[nhdrs++] = (RosieHttpHeader){ "x-api-key", key };
        hdrs[nhdrs++] = (RosieHttpHeader){ "anthropic-version", "2023-06-01" };
    } else if (p->driver == ROSIE_DRV_GEMINI) {
        if (key[0]) hdrs[nhdrs++] = (RosieHttpHeader){ "x-goog-api-key", key };
    } else if (key[0]) {
        snprintf(auth_hdr, sizeof(auth_hdr), "Bearer %s", key);
        hdrs[nhdrs++] = (RosieHttpHeader){ "Authorization", auth_hdr };
    }
    for (size_t i = 0u; i < p->extra_header_count && i < ROSIE_MAX_EXTRA_HEADERS && nhdrs < 8u; i++) {
        if (p->extra_headers[i].key[0]) {
            hdrs[nhdrs++] = (RosieHttpHeader){ p->extra_headers[i].key, p->extra_headers[i].value };
        }
    }

    int max_attempts = (p->max_retries >= 0 ? p->max_retries : 0) + 1;
    bool self_healed_400 = false;
    bool ok = false;

    for (int attempt = 0; attempt < max_attempts; attempt++) {
        res->attempts++;
        RosieStr body;
        rosie_str_init(&body, 1024u);
        const char *b64_ptr = (img_b64.len > 0u && (m->unsupported_params & ROSIE_UPARAM_VISION) == 0u)
                                  ? img_b64.data : NULL;
        if (p->driver == ROSIE_DRV_ANTHROPIC) {
            build_anthropic_body(m, req, eff_think, eff_temp, eff_max_tok, b64_ptr, &body);
        } else if (p->driver == ROSIE_DRV_GEMINI) {
            build_gemini_body(m, req, eff_think, eff_temp, eff_max_tok, b64_ptr, &body);
        } else {
            build_openai_body(m, req, eff_think, eff_temp, eff_max_tok, b64_ptr, &body);
        }

        SseParserState sp;
        memset(&sp, 0, sizeof(sp));
        sp.driver = p->driver;
        rosie_str_init(&sp.line_buf, 256u);
        rosie_str_init(&sp.raw_fallback, 0u);
        rosie_str_clear(&res->text);
        rosie_str_clear(&res->thinking);
        rosie_str_init(&res->text, 256u);
        rosie_str_init(&res->thinking, 0u);
        rosie_think_stream_init(&sp.ts, &res->text, &res->thinking,
                                req->on_text, req->on_thinking, req->cb_ud);

        RosieHttpRequest hreq;
        memset(&hreq, 0, sizeof(hreq));
        hreq.method             = "POST";
        hreq.url                = url;
        hreq.headers            = hdrs;
        hreq.header_count       = nhdrs;
        hreq.body               = body.data ? body.data : "{}";
        hreq.body_len           = body.len;
        hreq.connect_timeout_ms = p->connect_timeout_ms;
        hreq.timeout_ms         = (m->timeout_ms > 0) ? m->timeout_ms : p->read_timeout_ms;
        hreq.cancel             = req->cancel;
        if (req->stream) {
            hreq.on_chunk = sse_on_chunk;
            hreq.chunk_ud = &sp;
        }

        RosieHttpResponse hres;
        rosie_http_response_init(&hres);
        bool sent_ok = rosie_http_send(rt->http, &hreq, &hres);
        rosie_str_clear(&body);

        res->ttft_ms   = hres.ttft_ms;
        res->total_ms  = hres.total_ms;
        res->cancelled = hres.cancelled;

        if (hres.cancelled) {
            rosie_strlcpy(res->error, "cancelled", sizeof(res->error));
            rosie_str_clear(&sp.line_buf);
            rosie_str_clear(&sp.raw_fallback);
            rosie_http_response_clear(&hres);
            break;
        }

        if (sent_ok && hres.status_code >= 200 && hres.status_code < 300) {
            if (req->stream) {
                if (sp.line_buf.len > 0u) sse_process_line(&sp, sp.line_buf.data);
                if (!sp.got_any_sse && sp.raw_fallback.len > 0u) {
                    parse_non_stream_body(p->driver, sp.raw_fallback.data, &sp.ts);
                }
            } else if (hres.body.data) {
                parse_non_stream_body(p->driver, hres.body.data, &sp.ts);
            }
            rosie_think_stream_flush(&sp.ts);
            ok = (res->text.len > 0u || res->thinking.len > 0u);
            if (!ok) rosie_strlcpy(res->error, "empty model response", sizeof(res->error));
            breaker_record(rt, p->id, ok);
            rosie_str_clear(&sp.line_buf);
            rosie_str_clear(&sp.raw_fallback);
            rosie_http_response_clear(&hres);
            break;
        }

        /* Never retry after visible tokens have already been emitted to HUD/TTS! */
        if (sp.ts.emitted_visible) {
            snprintf(res->error, sizeof(res->error), "stream interrupted (HTTP %d)", hres.status_code);
            rosie_str_clear(&sp.line_buf);
            rosie_str_clear(&sp.raw_fallback);
            rosie_http_response_clear(&hres);
            break;
        }

        /* Layer 2 Runtime Self-Healing: HTTP 400 rejected optional parameter -> auto-downgrade once! */
        if (hres.status_code == 400 && !self_healed_400 && hres.body.data) {
            uint32_t bad_bit = detect_rejected_param_bit(hres.body.data);
            if (bad_bit != 0u && (m->unsupported_params & bad_bit) == 0u) {
                m->unsupported_params |= bad_bit;
                self_healed_400 = true;
                max_attempts++; /* grant one clean retry without the rejected parameter */
                rosie_str_clear(&sp.line_buf);
                rosie_str_clear(&sp.raw_fallback);
                rosie_http_response_clear(&hres);
                continue;
            }
        }

        /* Classify fatal vs retryable errors */
        bool retryable = (!sent_ok || hres.status_code == 429 ||
                          hres.status_code == 500 || hres.status_code == 502 ||
                          hres.status_code == 503 || hres.status_code == 504);
        if (hres.status_code == 401 || hres.status_code == 403 || hres.status_code == 404 || hres.status_code == 400) {
            retryable = false;
        }
        if (hres.status_code >= 400) {
            snprintf(res->error, sizeof(res->error), "HTTP %d from %s", hres.status_code, p->name);
        } else if (hres.error[0]) {
            rosie_strlcpy(res->error, hres.error, sizeof(res->error));
        } else {
            rosie_strlcpy(res->error, "request failed", sizeof(res->error));
        }

        int wait_ms = 0;
        if (retryable && attempt + 1 < max_attempts) {
            wait_ms = (hres.retry_after_ms > 0) ? hres.retry_after_ms : (250 << attempt);
            if (wait_ms > 2000) retryable = false; /* Don't stall voice turns >2s — fail over instead! */
        }

        rosie_str_clear(&sp.line_buf);
        rosie_str_clear(&sp.raw_fallback);
        rosie_http_response_clear(&hres);

        if (!retryable) {
            if (hres.status_code == 429 || hres.status_code >= 500 || hres.status_code == 0) {
                breaker_record(rt, p->id, false);
            }
            break;
        }
        if (wait_ms > 0) rosie_sleep_ms((uint32_t)wait_ms);
    }

    rosie_str_clear(&img_b64);
    /* Scrub resolved secret from stack */
    memset(key, 0, sizeof(key));
    memset(auth_hdr, 0, sizeof(auth_hdr));
    return ok;
}

/* =========================================================================
 * 8. Role Router (Privacy Gate + Ordered Fallback Chain + Role Overrides)
 * ========================================================================= */

static bool try_candidate(RosieInferRouter        *rt,
                          RosieModelSpec          *m,
                          const RosieRoleBinding  *bind_opt,
                          const RosieInferRequest *req,
                          bool                     is_fallback,
                          RosieInferResult        *res) {
    const RosieProvider *p = rosie_model_registry_find_provider_c(&rt->reg, m->provider_id);
    if (!p || !p->enabled) {
        rosie_strlcpy(res->error, "provider disabled or missing", sizeof(res->error));
        return false;
    }

    /* Non-negotiable Privacy Gate: Incognito / Auto-Hush HARD-BLOCKS cloud providers! */
    if ((req->incognito || req->auto_hush) && p->privacy_zone == ROSIE_PRIV_CLOUD) {
        res->blocked_by_privacy = true;
        rosie_strlcpy(res->error, "cloud provider blocked by local-only privacy gate", sizeof(res->error));
        return false;
    }
    if (req->has_vault_data && p->privacy_zone == ROSIE_PRIV_CLOUD && !p->allow_vault_to_cloud) {
        res->blocked_by_privacy = true;
        rosie_strlcpy(res->error, "personal vault data restricted to local/allowed providers", sizeof(res->error));
        return false;
    }

    /* Resolve effective overrides (role override > model setting > request default) */
    RosieThinkingMode eff_think = (bind_opt && bind_opt->override_thinking >= 0)
                                      ? (RosieThinkingMode)bind_opt->override_thinking
                                      : m->thinking_mode;
    float eff_temp = (bind_opt && bind_opt->override_temp >= 0.0f)
                         ? bind_opt->override_temp
                         : (m->temperature >= 0.0f ? m->temperature : req->default_temp);
    int eff_max = (bind_opt && bind_opt->override_max_tokens > 0)
                      ? bind_opt->override_max_tokens
                      : (m->max_tokens > 0 ? m->max_tokens : req->default_max_tokens);

    if (p->driver == ROSIE_DRV_LOCAL_LLAMACPP) {
        if (!rt->local_fn) {
            rosie_strlcpy(res->error, "local inference bridge not wired", sizeof(res->error));
            return false;
        }
        bool ok = rt->local_fn(m, req, res, rt->local_ud);
        if (ok) {
            res->ok            = true;
            res->used_fallback = is_fallback;
            rosie_strlcpy(res->used_provider_id, p->id, sizeof(res->used_provider_id));
            rosie_strlcpy(res->used_model_id, m->id, sizeof(res->used_model_id));
            rosie_strlcpy(res->used_wire_model, m->model_id, sizeof(res->used_wire_model));
        }
        return ok;
    }

    if (breaker_is_open(rt, p->id)) {
        rosie_strlcpy(res->error, "provider circuit breaker open", sizeof(res->error));
        return false;
    }

    bool ok = execute_remote_candidate(rt, m, p, req, eff_think, eff_temp, eff_max, res);
    if (ok) {
        res->ok            = true;
        res->used_fallback = is_fallback;
        rosie_strlcpy(res->used_provider_id, p->id, sizeof(res->used_provider_id));
        rosie_strlcpy(res->used_model_id, m->id, sizeof(res->used_model_id));
        rosie_strlcpy(res->used_wire_model, m->model_id, sizeof(res->used_wire_model));
    }
    return ok;
}

bool rosie_infer_run_role(RosieInferRouter        *rt,
                          RosieModelRole           role,
                          const RosieInferRequest *req,
                          RosieInferResult        *res) {
    if (!rt || !req || !res || role >= ROSIE_MROLE_COUNT) return false;
    rosie_infer_result_clear(res);
    rosie_infer_result_init(res);

    const RosieRoleBinding *b = &rt->reg.bindings[role];
    const char *chain[1 + ROSIE_MAX_FALLBACKS];
    size_t n_chain = 0u;
    if (b->primary_model_id[0]) chain[n_chain++] = b->primary_model_id;
    for (size_t i = 0u; i < b->fallback_count && i < ROSIE_MAX_FALLBACKS; i++) {
        if (b->fallback_ids[i][0]) chain[n_chain++] = b->fallback_ids[i];
    }

    for (size_t i = 0u; i < n_chain; i++) {
        RosieModelSpec *m = rosie_model_registry_find_model(&rt->reg, chain[i]);
        if (!m) continue;
        if (try_candidate(rt, m, b, req, i > 0u, res)) {
            return true;
        }
        if (res->cancelled) return false;
    }
    return false;
}

bool rosie_infer_run_model(RosieInferRouter        *rt,
                           const char              *model_id,
                           const RosieInferRequest *req,
                           RosieInferResult        *res) {
    if (!rt || !model_id || !req || !res) return false;
    rosie_infer_result_clear(res);
    rosie_infer_result_init(res);
    RosieModelSpec *m = rosie_model_registry_find_model(&rt->reg, model_id);
    if (!m) {
        rosie_strlcpy(res->error, "model not found", sizeof(res->error));
        return false;
    }
    return try_candidate(rt, m, NULL, req, false, res);
}

bool rosie_infer_role_uses_remote(RosieInferRouter *rt, RosieModelRole role) {
    if (!rt || role >= ROSIE_MROLE_COUNT) return false;
    const RosieRoleBinding *b = &rt->reg.bindings[role];
    if (!b->primary_model_id[0]) return false;
    const RosieModelSpec *m = rosie_model_registry_find_model_c(&rt->reg, b->primary_model_id);
    if (!m) return false;
    const RosieProvider *p = rosie_model_registry_find_provider_c(&rt->reg, m->provider_id);
    return (p && p->enabled && p->driver != ROSIE_DRV_LOCAL_LLAMACPP);
}

/* =========================================================================
 * 9. Layer 1 Live `/models` Fetch & Layer 2 Fast Active Model Probe
 * ========================================================================= */

size_t rosie_infer_list_provider_models(RosieInferRouter *rt,
                                        const char       *provider_id,
                                        RosieModelSpec   *out,
                                        size_t            out_cap,
                                        char             *err_out,
                                        size_t            err_cap) {
    if (err_out && err_cap > 0u) err_out[0] = '\0';
    if (!rt || !rt->http || !provider_id || !out || out_cap == 0u) return 0u;
    const RosieProvider *p = rosie_model_registry_find_provider_c(&rt->reg, provider_id);
    if (!p) {
        if (err_out) rosie_strlcpy(err_out, "provider not found", err_cap);
        return 0u;
    }
    if (p->driver == ROSIE_DRV_LOCAL_LLAMACPP) {
        if (err_out) rosie_strlcpy(err_out, "local provider uses local GGUF discovery", err_cap);
        return 0u;
    }

    char url[512];
    build_url_join(p->base_url, "/models", url, sizeof(url));

    char key[256] = "", auth_hdr[320] = "";
    (void)rosie_provider_resolve_api_key(p, key, sizeof(key));

    RosieHttpHeader hdrs[8];
    size_t nhdrs = 0u;
    if (p->driver == ROSIE_DRV_ANTHROPIC) {
        if (key[0]) hdrs[nhdrs++] = (RosieHttpHeader){ "x-api-key", key };
        hdrs[nhdrs++] = (RosieHttpHeader){ "anthropic-version", "2023-06-01" };
    } else if (p->driver == ROSIE_DRV_GEMINI) {
        if (key[0]) hdrs[nhdrs++] = (RosieHttpHeader){ "x-goog-api-key", key };
    } else if (key[0]) {
        snprintf(auth_hdr, sizeof(auth_hdr), "Bearer %s", key);
        hdrs[nhdrs++] = (RosieHttpHeader){ "Authorization", auth_hdr };
    }

    RosieHttpRequest hreq;
    memset(&hreq, 0, sizeof(hreq));
    hreq.method             = "GET";
    hreq.url                = url;
    hreq.headers            = hdrs;
    hreq.header_count       = nhdrs;
    hreq.connect_timeout_ms = p->connect_timeout_ms;
    hreq.timeout_ms         = 10000;

    RosieHttpResponse hres;
    rosie_http_response_init(&hres);
    bool ok = rosie_http_send(rt->http, &hreq, &hres);
    memset(key, 0, sizeof(key));
    memset(auth_hdr, 0, sizeof(auth_hdr));

    if (!ok || hres.status_code < 200 || hres.status_code >= 300 || !hres.body.data) {
        if (err_out) {
            snprintf(err_out, err_cap, "HTTP %d %s", hres.status_code, hres.error);
        }
        rosie_http_response_clear(&hres);
        return 0u;
    }

    size_t n = rosie_model_parse_provider_models_json(p->driver, p->id, hres.body.data, out, out_cap);
    rosie_http_response_clear(&hres);
    return n;
}

bool rosie_infer_probe_model(RosieInferRouter *rt,
                             const char       *model_id,
                             bool              test_vision,
                             RosieProbeResult *out) {
    if (!rt || !model_id || !out) return false;
    memset(out, 0, sizeof(*out));
    RosieModelSpec *m = rosie_model_registry_find_model(&rt->reg, model_id);
    if (!m) {
        rosie_strlcpy(out->note, "model not found", sizeof(out->note));
        return false;
    }
    const RosieProvider *pr = rosie_model_registry_find_provider_c(&rt->reg, m->provider_id);
    if (pr && pr->driver == ROSIE_DRV_LOCAL_LLAMACPP && !rt->local_fn) {
        out->ok           = true;
        out->streaming_ok = true;
        out->vision_ok    = (rosie_model_effective_caps(m) & ROSIE_MCAP_VISION) != 0u;
        out->thinking_ok  = (rosie_model_effective_caps(m) & ROSIE_MCAP_THINKING) != 0u;
        snprintf(out->note, sizeof(out->note), "Local ready · %.110s%s",
                 m->model_id[0] ? m->model_id : "auto",
                 out->vision_ok ? " · Vision" : "");
        m->probed        = true;
        m->last_probe_ok = true;
        m->last_ttft_ms  = 0;
        rosie_strlcpy(m->last_probe_note, out->note, sizeof(m->last_probe_note));
        return true;
    }

    RosieInferRequest req;
    memset(&req, 0, sizeof(req));
    req.system_prompt      = "Reply with OK.";
    req.user_prompt        = "Ping";
    req.default_temp       = 0.0f;
    req.default_max_tokens = 12;
    req.stream             = true;

    RosieInferResult r;
    rosie_infer_result_init(&r);
    bool ok = rosie_infer_run_model(rt, model_id, &req, &r);
    out->ok           = ok;
    out->ttft_ms      = (int)r.ttft_ms;
    out->streaming_ok = ok;
    out->thinking_ok  = (r.thinking.len > 0u) || ((rosie_model_effective_caps(m) & ROSIE_MCAP_THINKING) != 0u);
    if (!ok) {
        rosie_strlcpy(out->note, r.error[0] ? r.error : "probe failed", sizeof(out->note));
    }
    rosie_infer_result_clear(&r);

    if (ok && test_vision) {
        uint8_t img_16[16 * 16 * 3];
        memset(img_16, 128, sizeof(img_16));
        RosieInferImage im = { .rgb = img_16, .width = 16, .height = 16 };
        m->caps |= ROSIE_MCAP_VISION;
        req.image = &im;
        req.user_prompt = "Reply OK.";
        rosie_infer_result_init(&r);
        out->vision_ok = rosie_infer_run_model(rt, model_id, &req, &r);
        if (!out->vision_ok) {
            m->caps &= ~ROSIE_MCAP_VISION;
            m->unsupported_params |= ROSIE_UPARAM_VISION;
        }
        rosie_infer_result_clear(&r);
    }

    m->probed        = true;
    m->last_probe_ok = out->ok;
    m->last_ttft_ms  = out->ttft_ms;
    if (out->ok) {
        snprintf(out->note, sizeof(out->note), "OK · %d ms TTFT%s",
                 out->ttft_ms, out->vision_ok ? " · Vision" : "");
    }
    rosie_strlcpy(m->last_probe_note, out->note, sizeof(m->last_probe_note));
    return out->ok;
}
