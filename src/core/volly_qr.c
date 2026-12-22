/* Pure C17 ISO/IEC 18004 QR Code Generator (Versions 1..12, Byte Mode, EC Level L). */
#include "volly_qr.h"
#include "volly_base.h"

#include <stdlib.h>
#include <string.h>

/* ISO/IEC 18004 Table 9 — EC Level L parameters for Versions 1..12 */
typedef struct {
    int total_codewords;
    int ec_per_block;
    int blocks_g1;
    int data_cw_g1;
    int blocks_g2;
    int data_cw_g2;
    int align_count;
    int align_pos[4];
} QrVerSpec;

static const QrVerSpec kQrSpecs[VOLLY_QR_MAX_VERSION + 1] = {
    [0]  = { 0, 0, 0, 0, 0, 0, 0, {0} },
    [1]  = {  26,  7, 1,  19, 0,   0, 0, {0} },
    [2]  = {  44, 10, 1,  34, 0,   0, 2, {6, 18} },
    [3]  = {  70, 15, 1,  55, 0,   0, 2, {6, 22} },
    [4]  = { 100, 20, 1,  80, 0,   0, 2, {6, 26} },
    [5]  = { 134, 26, 1, 108, 0,   0, 2, {6, 30} },
    [6]  = { 172, 18, 2,  68, 0,   0, 2, {6, 34} },
    [7]  = { 196, 20, 2,  78, 0,   0, 3, {6, 22, 38} },
    [8]  = { 242, 24, 2,  97, 0,   0, 3, {6, 24, 42} },
    [9]  = { 292, 30, 2, 116, 0,   0, 3, {6, 26, 46} },
    [10] = { 346, 18, 2,  68, 2,  69, 3, {6, 28, 50} },
    [11] = { 404, 20, 4,  81, 0,   0, 3, {6, 30, 54} },
    [12] = { 466, 24, 2,  92, 2,  93, 3, {6, 32, 58} },
};

/* ---------- GF(256) Reed-Solomon arithmetic (primitive polynomial 0x11D) ---------- */

static uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1u) r ^= a;
        bool hi = (a & 0x80u) != 0;
        a <<= 1;
        if (hi) a ^= 0x1Du;
        b >>= 1;
    }
    return r;
}

static void rs_compute_divisor(int degree, uint8_t *gen) {
    memset(gen, 0, (size_t)degree);
    gen[degree - 1] = 1;
    uint8_t root = 1;
    for (int i = 0; i < degree; i++) {
        for (int j = 0; j < degree; j++) {
            gen[j] = gf_mul(gen[j], root);
            if (j + 1 < degree) gen[j] ^= gen[j + 1];
        }
        root = gf_mul(root, 0x02u);
    }
}

static void rs_compute_remainder(const uint8_t *data, int data_len,
                                 const uint8_t *gen, int degree, uint8_t *rem) {
    memset(rem, 0, (size_t)degree);
    for (int i = 0; i < data_len; i++) {
        uint8_t factor = data[i] ^ rem[0];
        memmove(rem, rem + 1, (size_t)(degree - 1));
        rem[degree - 1] = 0;
        for (int j = 0; j < degree; j++) {
            rem[j] ^= gf_mul(gen[j], factor);
        }
    }
}

/* ---------- Bitstream builder ---------- */

typedef struct {
    uint8_t *buf;
    int      bit_len;
} BitBuf;

static void bb_append(BitBuf *bb, uint32_t val, int nbits) {
    for (int i = nbits - 1; i >= 0; i--) {
        int byte_idx = bb->bit_len >> 3;
        int bit_idx  = 7 - (bb->bit_len & 7);
        if ((val >> i) & 1u) bb->buf[byte_idx] |= (uint8_t)(1u << bit_idx);
        bb->bit_len++;
    }
}

/* ---------- Matrix helpers ---------- */

static inline void set_mod(uint8_t *m, uint8_t *is_fn, int sz, int x, int y, bool dark) {
    if (x < 0 || y < 0 || x >= sz || y >= sz) return;
    m[y * sz + x]     = dark ? 1u : 0u;
    is_fn[y * sz + x] = 1u;
}

static void draw_finder(uint8_t *m, uint8_t *is_fn, int sz, int cx, int cy) {
    for (int dy = -4; dy <= 4; dy++) {
        for (int dx = -4; dx <= 4; dx++) {
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            int dist = adx > ady ? adx : ady;
            bool dark = (dist != 2 && dist != 4);
            set_mod(m, is_fn, sz, cx + dx, cy + dy, dark);
        }
    }
}

static void draw_alignment(uint8_t *m, uint8_t *is_fn, int sz, int cx, int cy) {
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            int dist = adx > ady ? adx : ady;
            set_mod(m, is_fn, sz, cx + dx, cy + dy, dist != 1);
        }
    }
}

static void draw_format_bits(uint8_t *m, uint8_t *is_fn, int sz, int mask) {
    /* EC Level L format indicator = 0b01 */
    uint32_t data = (1u << 3) | (uint32_t)(mask & 7);
    uint32_t rem  = data;
    for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537u);
    uint32_t bits = ((data << 10) | rem) ^ 0x5412u;

    /* First copy: around top-left finder */
    for (int i = 0; i <= 5; i++) set_mod(m, is_fn, sz, 8, i, ((bits >> i) & 1u) != 0);
    set_mod(m, is_fn, sz, 8, 7, ((bits >> 6) & 1u) != 0);
    set_mod(m, is_fn, sz, 8, 8, ((bits >> 7) & 1u) != 0);
    set_mod(m, is_fn, sz, 7, 8, ((bits >> 8) & 1u) != 0);
    for (int i = 9; i < 15; i++) set_mod(m, is_fn, sz, 14 - i, 8, ((bits >> i) & 1u) != 0);

    /* Second copy: top-right & bottom-left */
    for (int i = 0; i < 8; i++)  set_mod(m, is_fn, sz, sz - 1 - i, 8, ((bits >> i) & 1u) != 0);
    for (int i = 8; i < 15; i++) set_mod(m, is_fn, sz, 8, sz - 15 + i, ((bits >> i) & 1u) != 0);
    set_mod(m, is_fn, sz, 8, sz - 8, true); /* mandatory dark module */
}

static void draw_version_bits(uint8_t *m, uint8_t *is_fn, int sz, int ver) {
    if (ver < 7) return;
    uint32_t rem = (uint32_t)ver;
    for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25u);
    uint32_t bits = ((uint32_t)ver << 12) | rem;
    for (int i = 0; i < 18; i++) {
        bool bit = ((bits >> i) & 1u) != 0;
        int a = sz - 11 + (i % 3);
        int b = i / 3;
        set_mod(m, is_fn, sz, a, b, bit);
        set_mod(m, is_fn, sz, b, a, bit);
    }
}

static bool mask_bit(int mask, int x, int y) {
    switch (mask) {
        case 0: return ((x + y) % 2) == 0;
        case 1: return (y % 2) == 0;
        case 2: return (x % 3) == 0;
        case 3: return ((x + y) % 3) == 0;
        case 4: return (((y / 2) + (x / 3)) % 2) == 0;
        case 5: return ((x * y) % 2 + (x * y) % 3) == 0;
        case 6: return ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0;
        case 7: return ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0;
        default: return false;
    }
}

static int score_penalty(const uint8_t *m, int sz) {
    int score = 0;
    /* Rule 1: 5+ consecutive same-color modules in rows & cols */
    for (int y = 0; y < sz; y++) {
        int run_r = 1, run_c = 1;
        for (int x = 1; x < sz; x++) {
            if (m[y * sz + x] == m[y * sz + x - 1]) run_r++;
            else { if (run_r >= 5) score += run_r - 2; run_r = 1; }
            if (m[x * sz + y] == m[(x - 1) * sz + y]) run_c++;
            else { if (run_c >= 5) score += run_c - 2; run_c = 1; }
        }
        if (run_r >= 5) score += run_r - 2;
        if (run_c >= 5) score += run_c - 2;
    }
    /* Rule 2: 2x2 solid blocks */
    for (int y = 0; y < sz - 1; y++) {
        for (int x = 0; x < sz - 1; x++) {
            uint8_t c = m[y * sz + x];
            if (c == m[y * sz + x + 1] && c == m[(y + 1) * sz + x] && c == m[(y + 1) * sz + x + 1]) {
                score += 3;
            }
        }
    }
    /* Rule 3: finder-like 1:1:3:1:1 patterns (1011101 + 4 lights on either side) */
    for (int y = 0; y < sz; y++) {
        for (int x = 0; x <= sz - 11; x++) {
            const uint8_t *r = m + y * sz + x;
            if ((r[0] && !r[1] && r[2] && r[3] && r[4] && !r[5] && r[6] && !r[7] && !r[8] && !r[9] && !r[10]) ||
                (!r[0] && !r[1] && !r[2] && !r[3] && r[4] && !r[5] && r[6] && r[7] && r[8] && !r[9] && r[10])) {
                score += 40;
            }
            uint8_t c[11];
            for (int k = 0; k < 11; k++) c[k] = m[(x + k) * sz + y];
            if ((c[0] && !c[1] && c[2] && c[3] && c[4] && !c[5] && c[6] && !c[7] && !c[8] && !c[9] && !c[10]) ||
                (!c[0] && !c[1] && !c[2] && !c[3] && c[4] && !c[5] && c[6] && c[7] && c[8] && !c[9] && c[10])) {
                score += 40;
            }
        }
    }
    /* Rule 4: dark/light balance */
    int dark = 0, total = sz * sz;
    for (int i = 0; i < total; i++) dark += m[i];
    int pct_diff = abs(dark * 20 - total * 10) / total;
    score += pct_diff * 10;
    return score;
}

bool volly_qr_encode(const uint8_t *data, size_t len, VollyQr *out) {
    if (!data || len == 0 || !out) return false;

    /* 1. Pick smallest QR version 1..12 (EC-L, Byte mode) that fits `len` bytes */
    int ver = 0;
    for (int v = 1; v <= VOLLY_QR_MAX_VERSION; v++) {
        const QrVerSpec *sp = &kQrSpecs[v];
        int data_cap_bytes = sp->blocks_g1 * sp->data_cw_g1 + sp->blocks_g2 * sp->data_cw_g2;
        int hdr_bits = 4 + ((v <= 9) ? 8 : 16);
        int need_bits = hdr_bits + (int)len * 8;
        if (need_bits <= data_cap_bytes * 8) {
            ver = v;
            break;
        }
    }
    if (ver == 0) return false;

    const QrVerSpec *sp = &kQrSpecs[ver];
    int sz = ver * 4 + 17;
    int total_data_cw = sp->blocks_g1 * sp->data_cw_g1 + sp->blocks_g2 * sp->data_cw_g2;

    /* 2. Encode Byte-mode bitstream + terminator + zero pad + 0xEC/0x11 alternating pad */
    uint8_t raw_data[512];
    memset(raw_data, 0, sizeof(raw_data));
    BitBuf bb = { .buf = raw_data, .bit_len = 0 };
    bb_append(&bb, 0x4u, 4); /* Byte mode indicator */
    bb_append(&bb, (uint32_t)len, (ver <= 9) ? 8 : 16);
    for (size_t i = 0; i < len; i++) bb_append(&bb, data[i], 8);

    int cap_bits = total_data_cw * 8;
    int term = cap_bits - bb.bit_len;
    if (term > 4) term = 4;
    if (term > 0) bb_append(&bb, 0, term);
    while ((bb.bit_len & 7) != 0) bb_append(&bb, 0, 1);

    int cw_idx = bb.bit_len >> 3;
    uint8_t pad = 0xECu;
    while (cw_idx < total_data_cw) {
        raw_data[cw_idx++] = pad;
        pad = (pad == 0xECu) ? 0x11u : 0xECu;
    }

    /* 3. Compute Reed-Solomon EC codewords & interleave blocks */
    int num_blocks = sp->blocks_g1 + sp->blocks_g2;
    uint8_t gen[32];
    rs_compute_divisor(sp->ec_per_block, gen);

    uint8_t block_data[8][128];
    uint8_t block_ec[8][32];
    int     block_len[8];
    int     off = 0;
    for (int b = 0; b < num_blocks; b++) {
        int bl = (b < sp->blocks_g1) ? sp->data_cw_g1 : sp->data_cw_g2;
        block_len[b] = bl;
        memcpy(block_data[b], raw_data + off, (size_t)bl);
        off += bl;
        rs_compute_remainder(block_data[b], bl, gen, sp->ec_per_block, block_ec[b]);
    }

    uint8_t final_cw[512];
    int fc = 0;
    int max_bl = (sp->blocks_g2 > 0) ? sp->data_cw_g2 : sp->data_cw_g1;
    for (int i = 0; i < max_bl; i++) {
        for (int b = 0; b < num_blocks; b++) {
            if (i < block_len[b]) final_cw[fc++] = block_data[b][i];
        }
    }
    for (int i = 0; i < sp->ec_per_block; i++) {
        for (int b = 0; b < num_blocks; b++) {
            final_cw[fc++] = block_ec[b][i];
        }
    }

    /* 4. Draw fixed function patterns (finders, timing, alignment, format/version placeholders) */
    uint8_t base_m[VOLLY_QR_MAX_SIZE * VOLLY_QR_MAX_SIZE];
    uint8_t is_fn[VOLLY_QR_MAX_SIZE * VOLLY_QR_MAX_SIZE];
    memset(base_m, 0, sizeof(base_m));
    memset(is_fn, 0, sizeof(is_fn));

    /* Timing patterns */
    for (int i = 0; i < sz; i++) {
        set_mod(base_m, is_fn, sz, 6, i, (i % 2) == 0);
        set_mod(base_m, is_fn, sz, i, 6, (i % 2) == 0);
    }
    /* Finder patterns + separators */
    draw_finder(base_m, is_fn, sz, 3, 3);
    draw_finder(base_m, is_fn, sz, sz - 4, 3);
    draw_finder(base_m, is_fn, sz, 3, sz - 4);
    /* Alignment patterns */
    for (int i = 0; i < sp->align_count; i++) {
        for (int j = 0; j < sp->align_count; j++) {
            if ((i == 0 && j == 0) ||
                (i == 0 && j == sp->align_count - 1) ||
                (i == sp->align_count - 1 && j == 0)) {
                continue;
            }
            draw_alignment(base_m, is_fn, sz, sp->align_pos[i], sp->align_pos[j]);
        }
    }
    /* Reserve format & version areas */
    draw_format_bits(base_m, is_fn, sz, 0);
    draw_version_bits(base_m, is_fn, sz, ver);

    /* 5. Place interleaved data + EC bits in zigzag columns (right-to-left, skipping col 6) */
    int bit_idx = 0;
    int total_bits = fc * 8;
    bool upward = true;
    for (int right = sz - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int step = 0; step < sz; step++) {
            int y = upward ? (sz - 1 - step) : step;
            for (int dx = 0; dx < 2; dx++) {
                int x = right - dx;
                if (is_fn[y * sz + x]) continue;
                bool dark = false;
                if (bit_idx < total_bits) {
                    dark = ((final_cw[bit_idx >> 3] >> (7 - (bit_idx & 7))) & 1u) != 0;
                    bit_idx++;
                }
                base_m[y * sz + x] = dark ? 1u : 0u;
            }
        }
        upward = !upward;
    }

    /* 6. Evaluate all 8 ISO 18004 masks and keep the lowest-penalty symbol */
    int best_score = 0x7FFFFFFF;
    uint8_t cand[VOLLY_QR_MAX_SIZE * VOLLY_QR_MAX_SIZE];
    uint8_t dummy_fn[VOLLY_QR_MAX_SIZE * VOLLY_QR_MAX_SIZE];

    out->version = ver;
    out->size    = sz;
    for (int mask = 0; mask < 8; mask++) {
        memcpy(cand, base_m, (size_t)(sz * sz));
        for (int y = 0; y < sz; y++) {
            for (int x = 0; x < sz; x++) {
                if (!is_fn[y * sz + x] && mask_bit(mask, x, y)) {
                    cand[y * sz + x] ^= 1u;
                }
            }
        }
        draw_format_bits(cand, dummy_fn, sz, mask);
        int sc = score_penalty(cand, sz);
        if (sc < best_score) {
            best_score = sc;
            memcpy(out->modules, cand, (size_t)(sz * sz));
        }
    }
    return true;
}

bool volly_qr_encode_str(const char *utf8, VollyQr *out) {
    if (!utf8 || !*utf8) return false;
    return volly_qr_encode((const uint8_t *)utf8, strlen(utf8), out);
}

bool volly_qr_get(const VollyQr *qr, int x, int y) {
    if (!qr || x < 0 || y < 0 || x >= qr->size || y >= qr->size) return false;
    return qr->modules[y * qr->size + x] != 0;
}

char *volly_qr_render_utf8(const VollyQr *qr, int quiet_zone) {
    if (!qr || qr->size <= 0) return NULL;
    int qz = (quiet_zone >= 0 && quiet_zone <= 6) ? quiet_zone : 2;
    int total = qr->size + qz * 2;

    VollyStr s;
    volly_str_init(&s, (size_t)(total * (total / 2 + 2) * 4));
    /* Invert for dark terminal backgrounds: light module = bright block, dark module = empty */
    for (int y = -qz; y < qr->size + qz; y += 2) {
        for (int x = -qz; x < qr->size + qz; x++) {
            bool top_dark = volly_qr_get(qr, x, y);
            bool bot_dark = (y + 1 < qr->size + qz) ? volly_qr_get(qr, x, y + 1) : false;
            bool top_light = !top_dark;
            bool bot_light = !bot_dark;
            if (top_light && bot_light)      volly_str_append(&s, "\xE2\x96\x88"); /* █ */
            else if (top_light && !bot_light) volly_str_append(&s, "\xE2\x96\x80"); /* ▀ */
            else if (!top_light && bot_light) volly_str_append(&s, "\xE2\x96\x84"); /* ▄ */
            else                              volly_str_append_char(&s, ' ');
        }
        volly_str_append_char(&s, '\n');
    }
    return volly_str_take(&s);
}
