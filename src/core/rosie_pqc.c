/* Pure C17 Post-Quantum & Hybrid Cryptography Core (`src/core/rosie_pqc.c`).
 *
 * Implements FIPS 180-4 SHA-256, RFC 2104 HMAC-SHA-256, RFC 5869 HKDF-SHA-256,
 * FIPS 202 SHA3/SHAKE, RFC 7748 X25519, NIST FIPS 203 ML-KEM-768, Hybrid PQ KEM,
 * NIST SP 800-38D AES-256-GCM + `RSE1` envelope, RFC 7693 BLAKE2b, and RFC 9106 Argon2id.
 * Zero external library dependencies; portable across Linux, Windows (MinGW), macOS, and ARM.
 */
#include "core/rosie_pqc.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#ifdef ROSIE_HAS_TLS
#  include <mbedtls/gcm.h>
#endif

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <bcrypt.h>
#else
#  include <errno.h>
#  include <fcntl.h>
#  ifdef __linux__
#    include <sys/random.h>
#  endif
#  include <unistd.h>
#endif

/* ========================================================================= *
 *  0. Portable Endianness, Bit-Rotation & Constant-Time Primitives          *
 * ========================================================================= */

static uint32_t load32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static void store32_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t load32_le(const uint8_t *p) {
    return  (uint32_t)p[0]        | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void store32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint64_t load64_be(const uint8_t *p) {
    return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) |
           ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
           ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
           ((uint64_t)p[6] << 8)  |  (uint64_t)p[7];
}

static void store64_be(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)(v >> 56);
    p[1] = (uint8_t)(v >> 48);
    p[2] = (uint8_t)(v >> 40);
    p[3] = (uint8_t)(v >> 32);
    p[4] = (uint8_t)(v >> 24);
    p[5] = (uint8_t)(v >> 16);
    p[6] = (uint8_t)(v >> 8);
    p[7] = (uint8_t)v;
}

static uint64_t load64_le(const uint8_t *p) {
    return  (uint64_t)p[0]        | ((uint64_t)p[1] << 8)  |
           ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24) |
           ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

static void store64_le(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
    p[4] = (uint8_t)(v >> 32);
    p[5] = (uint8_t)(v >> 40);
    p[6] = (uint8_t)(v >> 48);
    p[7] = (uint8_t)(v >> 56);
}

static uint32_t rotr32(uint32_t x, unsigned int n) {
    return (x >> n) | (x << (32u - n));
}

static uint64_t rotl64(uint64_t x, unsigned int n) {
    return (x << n) | (x >> (64u - n));
}

static uint64_t rotr64(uint64_t x, unsigned int n) {
    return (x >> n) | (x << (64u - n));
}

/* ========================================================================= *
 *  1. Secure Memory, Constant-Time Comparison & Portable CSPRNG             *
 * ========================================================================= */

void rosie_secure_zero(void *ptr, size_t len) {
    if (!ptr || len == 0) {
        return;
    }
    /* Volatile byte pointer prevents dead-store elimination by the compiler. */
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    for (size_t i = 0; i < len; i++) {
        p[i] = 0;
    }
}

bool rosie_ct_memeq(const void *a, const void *b, size_t len) {
    if (len == 0) {
        return true;
    }
    if (!a || !b) {
        return false;
    }
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= (uint8_t)(pa[i] ^ pb[i]);
    }
    volatile uint8_t v = diff;
    return v == 0;
}

static bool ct_is_all_zero32(const uint8_t x[32]) {
    uint8_t acc = 0;
    for (size_t i = 0; i < 32; i++) {
        acc |= x[i];
    }
    volatile uint8_t v = acc;
    return v == 0;
}

bool rosie_csprng(uint8_t *out, size_t len) {
    if (len == 0) {
        return true;
    }
    if (!out) {
        return false;
    }
#ifdef ROSIE_HAS_TLS
#  include <mbedtls/gcm.h>
#endif

#ifdef _WIN32
    size_t done = 0;
    while (done < len) {
        size_t rem = len - done;
        ULONG chunk = (rem > 0x40000000u) ? 0x40000000u : (ULONG)rem;
        NTSTATUS st = BCryptGenRandom(NULL, out + done, chunk, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        if (st != 0) {
            rosie_secure_zero(out, len);
            return false;
        }
        done += (size_t)chunk;
    }
    return true;
#else
#  ifdef __linux__
    {
        size_t done = 0;
        bool fallback = false;
        while (done < len) {
            ssize_t n = getrandom(out + done, len - done, 0u);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == ENOSYS) {
                    fallback = true;
                    break;
                }
                rosie_secure_zero(out, len);
                return false;
            }
            if (n == 0) {
                fallback = true;
                break;
            }
            done += (size_t)n;
        }
        if (!fallback) {
            return true;
        }
    }
#  endif
    int flags = O_RDONLY;
#  ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#  endif
    int fd = -1;
    do {
        fd = open("/dev/urandom", flags);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return false;
    }

    size_t done = 0;
    while (done < len) {
        ssize_t n = read(fd, out + done, len - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            rosie_secure_zero(out, len);
            return false;
        }
        if (n == 0) {
            close(fd);
            rosie_secure_zero(out, len);
            return false;
        }
        done += (size_t)n;
    }
    close(fd);
    return true;
#endif
}

/* ========================================================================= *
 *  2. FIPS 180-4 SHA-256, RFC 2104 HMAC-SHA-256, RFC 5869 HKDF-SHA-256      *
 * ========================================================================= */

static const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

typedef struct {
    uint32_t state[8];
    uint64_t total_bytes;
    uint8_t buf[64];
    size_t buf_len;
} Sha256Ctx;

static void sha256_compress(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (size_t i = 0; i < 16; i++) {
        w[i] = load32_be(block + 4u * i);
    }
    for (size_t i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19)  ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

    for (size_t i = 0; i < 64; i++) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + s1 + ch + SHA256_K[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;

        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
    rosie_secure_zero(w, sizeof(w));
}

static void sha256_init(Sha256Ctx *ctx) {
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->total_bytes = 0;
    ctx->buf_len = 0;
}

static void sha256_update(Sha256Ctx *ctx, const uint8_t *data, size_t len) {
    if (!data || len == 0) {
        return;
    }
    ctx->total_bytes += (uint64_t)len;
    size_t off = 0;
    if (ctx->buf_len > 0) {
        size_t take = 64u - ctx->buf_len;
        if (take > len) {
            take = len;
        }
        memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += take;
        off += take;
        if (ctx->buf_len == 64u) {
            sha256_compress(ctx->state, ctx->buf);
            ctx->buf_len = 0;
        }
    }
    while (off + 64u <= len) {
        sha256_compress(ctx->state, data + off);
        off += 64u;
    }
    if (off < len) {
        ctx->buf_len = len - off;
        memcpy(ctx->buf, data + off, ctx->buf_len);
    }
}

static void sha256_final(Sha256Ctx *ctx, uint8_t out[ROSIE_SHA256_BYTES]) {
    uint64_t total_bits = ctx->total_bytes * 8ULL;
    ctx->buf[ctx->buf_len++] = 0x80u;
    if (ctx->buf_len > 56u) {
        memset(ctx->buf + ctx->buf_len, 0, 64u - ctx->buf_len);
        sha256_compress(ctx->state, ctx->buf);
        ctx->buf_len = 0;
    }
    memset(ctx->buf + ctx->buf_len, 0, 56u - ctx->buf_len);
    store64_be(ctx->buf + 56u, total_bits);
    sha256_compress(ctx->state, ctx->buf);
    for (size_t i = 0; i < 8; i++) {
        store32_be(out + 4u * i, ctx->state[i]);
    }
    rosie_secure_zero(ctx, sizeof(*ctx));
}

void rosie_sha256(const uint8_t *data, size_t len, uint8_t out[ROSIE_SHA256_BYTES]) {
    if (!out) {
        return;
    }
    Sha256Ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}

void rosie_sha256_hex(const uint8_t *data, size_t len, char hex_out[65]) {
    if (!hex_out) {
        return;
    }
    static const char HEX[] = "0123456789abcdef";
    uint8_t digest[ROSIE_SHA256_BYTES];
    rosie_sha256(data, len, digest);
    for (size_t i = 0; i < ROSIE_SHA256_BYTES; i++) {
        hex_out[2u * i]      = HEX[digest[i] >> 4];
        hex_out[2u * i + 1u] = HEX[digest[i] & 0x0Fu];
    }
    hex_out[64] = '\0';
    rosie_secure_zero(digest, sizeof(digest));
}

typedef struct {
    Sha256Ctx inner;
    uint8_t opad[64];
} HmacSha256Ctx;

static void hmac_sha256_init(HmacSha256Ctx *ctx, const uint8_t *key, size_t key_len) {
    uint8_t k_block[64];
    uint8_t ipad[64];
    memset(k_block, 0, sizeof(k_block));
    if (key && key_len > 64u) {
        rosie_sha256(key, key_len, k_block);
    } else if (key && key_len > 0) {
        memcpy(k_block, key, key_len);
    }
    for (size_t i = 0; i < 64u; i++) {
        ipad[i]      = (uint8_t)(k_block[i] ^ 0x36u);
        ctx->opad[i] = (uint8_t)(k_block[i] ^ 0x5Cu);
    }
    sha256_init(&ctx->inner);
    sha256_update(&ctx->inner, ipad, 64u);
    rosie_secure_zero(k_block, sizeof(k_block));
    rosie_secure_zero(ipad, sizeof(ipad));
}

static void hmac_sha256_update(HmacSha256Ctx *ctx, const uint8_t *data, size_t len) {
    sha256_update(&ctx->inner, data, len);
}

static void hmac_sha256_final(HmacSha256Ctx *ctx, uint8_t out[ROSIE_SHA256_BYTES]) {
    uint8_t inner_hash[ROSIE_SHA256_BYTES];
    sha256_final(&ctx->inner, inner_hash);
    Sha256Ctx outer;
    sha256_init(&outer);
    sha256_update(&outer, ctx->opad, 64u);
    sha256_update(&outer, inner_hash, ROSIE_SHA256_BYTES);
    sha256_final(&outer, out);
    rosie_secure_zero(inner_hash, sizeof(inner_hash));
    rosie_secure_zero(ctx, sizeof(*ctx));
}

void rosie_hmac_sha256(const uint8_t *key, size_t key_len,
                       const uint8_t *msg, size_t msg_len,
                       uint8_t out[ROSIE_SHA256_BYTES]) {
    if (!out) {
        return;
    }
    HmacSha256Ctx ctx;
    hmac_sha256_init(&ctx, key, key_len);
    hmac_sha256_update(&ctx, msg, msg_len);
    hmac_sha256_final(&ctx, out);
}

bool rosie_hkdf_sha256(const uint8_t *salt, size_t salt_len,
                       const uint8_t *ikm, size_t ikm_len,
                       const uint8_t *info, size_t info_len,
                       uint8_t *okm_out, size_t okm_len) {
    if (okm_len > 255u * ROSIE_SHA256_BYTES) {
        return false;
    }
    if (okm_len == 0) {
        return true;
    }
    if (!okm_out || (ikm_len > 0 && !ikm) || (info_len > 0 && !info)) {
        return false;
    }

    /* Extract: PRK = HMAC-SHA256(salt, IKM) using 32 zero bytes if salt is absent. */
    uint8_t zero_salt[ROSIE_SHA256_BYTES];
    memset(zero_salt, 0, sizeof(zero_salt));
    const uint8_t *eff_salt = (salt && salt_len > 0) ? salt : zero_salt;
    size_t eff_salt_len = (salt && salt_len > 0) ? salt_len : sizeof(zero_salt);

    uint8_t prk[ROSIE_SHA256_BYTES];
    rosie_hmac_sha256(eff_salt, eff_salt_len, ikm, ikm_len, prk);

    /* Expand: T(i) = HMAC-SHA256(PRK, T(i-1) || info || counter). */
    uint8_t t_prev[ROSIE_SHA256_BYTES];
    size_t written = 0;
    uint8_t counter = 1;
    while (written < okm_len) {
        HmacSha256Ctx hctx;
        hmac_sha256_init(&hctx, prk, sizeof(prk));
        if (counter > 1) {
            hmac_sha256_update(&hctx, t_prev, sizeof(t_prev));
        }
        if (info && info_len > 0) {
            hmac_sha256_update(&hctx, info, info_len);
        }
        hmac_sha256_update(&hctx, &counter, 1u);
        hmac_sha256_final(&hctx, t_prev);

        size_t take = okm_len - written;
        if (take > ROSIE_SHA256_BYTES) {
            take = ROSIE_SHA256_BYTES;
        }
        memcpy(okm_out + written, t_prev, take);
        written += take;
        counter++;
    }

    rosie_secure_zero(prk, sizeof(prk));
    rosie_secure_zero(t_prev, sizeof(t_prev));
    return true;
}

/* ========================================================================= *
 *  3. FIPS 202 Keccak-f[1600]: SHA3-256, SHA3-512, SHAKE128, SHAKE256       *
 * ========================================================================= */

static const uint64_t KECCAK_RC[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL,
    0x8000000080008000ULL, 0x000000000000808bULL, 0x0000000080000001ULL,
    0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL,
    0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
    0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
    0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL,
    0x000000000000800aULL, 0x800000008000000aULL, 0x8000000080008081ULL,
    0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL
};

static const unsigned int KECCAK_ROTC[24] = {
    1,  3,  6, 10, 15, 21, 28, 36, 45, 55,  2, 14,
   27, 41, 56,  8, 25, 43, 62, 18, 39, 61, 20, 44
};

static const size_t KECCAK_PILN[24] = {
   10,  7, 11, 17, 18,  3,  5, 16,  8, 21, 24,  4,
   15, 23, 19, 13, 12,  2, 20, 14, 22,  9,  6,  1
};

static void keccak_f1600(uint64_t st[25]) {
    uint64_t bc[5];
    for (size_t r = 0; r < 24; r++) {
        /* Theta */
        for (size_t x = 0; x < 5; x++) {
            bc[x] = st[x] ^ st[x + 5] ^ st[x + 10] ^ st[x + 15] ^ st[x + 20];
        }
        for (size_t x = 0; x < 5; x++) {
            uint64_t t = bc[(x + 4) % 5] ^ rotl64(bc[(x + 1) % 5], 1);
            for (size_t y = 0; y < 25; y += 5) {
                st[y + x] ^= t;
            }
        }
        /* Rho + Pi */
        uint64_t t = st[1];
        for (size_t i = 0; i < 24; i++) {
            size_t j = KECCAK_PILN[i];
            bc[0] = st[j];
            st[j] = rotl64(t, KECCAK_ROTC[i]);
            t = bc[0];
        }
        /* Chi */
        for (size_t y = 0; y < 25; y += 5) {
            for (size_t x = 0; x < 5; x++) {
                bc[x] = st[y + x];
            }
            for (size_t x = 0; x < 5; x++) {
                st[y + x] ^= (~bc[(x + 1) % 5]) & bc[(x + 2) % 5];
            }
        }
        /* Iota */
        st[0] ^= KECCAK_RC[r];
    }
}

typedef struct {
    uint64_t st[25];
    size_t rate;
    size_t pos;
    uint8_t domain_sep;
} KeccakCtx;

static void keccak_init(KeccakCtx *ctx, size_t rate, uint8_t domain_sep) {
    memset(ctx->st, 0, sizeof(ctx->st));
    ctx->rate = rate;
    ctx->pos = 0;
    ctx->domain_sep = domain_sep;
}

static void keccak_absorb(KeccakCtx *ctx, const uint8_t *in, size_t len) {
    if (!in || len == 0) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        ctx->st[ctx->pos >> 3] ^= (uint64_t)in[i] << (8u * (ctx->pos & 7u));
        ctx->pos++;
        if (ctx->pos == ctx->rate) {
            keccak_f1600(ctx->st);
            ctx->pos = 0;
        }
    }
}

static void keccak_finalize(KeccakCtx *ctx) {
    ctx->st[ctx->pos >> 3] ^= (uint64_t)ctx->domain_sep << (8u * (ctx->pos & 7u));
    size_t last = ctx->rate - 1u;
    ctx->st[last >> 3] ^= (uint64_t)0x80u << (8u * (last & 7u));
    keccak_f1600(ctx->st);
    ctx->pos = 0;
}

static void keccak_squeeze(KeccakCtx *ctx, uint8_t *out, size_t len) {
    if (!out || len == 0) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        out[i] = (uint8_t)(ctx->st[ctx->pos >> 3] >> (8u * (ctx->pos & 7u)));
        ctx->pos++;
        if (ctx->pos == ctx->rate) {
            keccak_f1600(ctx->st);
            ctx->pos = 0;
        }
    }
}

void rosie_sha3_256(const uint8_t *in, size_t in_len, uint8_t out[32]) {
    if (!out) {
        return;
    }
    KeccakCtx ctx;
    keccak_init(&ctx, 136u, 0x06u);
    keccak_absorb(&ctx, in, in_len);
    keccak_finalize(&ctx);
    keccak_squeeze(&ctx, out, 32u);
    rosie_secure_zero(&ctx, sizeof(ctx));
}

void rosie_sha3_512(const uint8_t *in, size_t in_len, uint8_t out[64]) {
    if (!out) {
        return;
    }
    KeccakCtx ctx;
    keccak_init(&ctx, 72u, 0x06u);
    keccak_absorb(&ctx, in, in_len);
    keccak_finalize(&ctx);
    keccak_squeeze(&ctx, out, 64u);
    rosie_secure_zero(&ctx, sizeof(ctx));
}

void rosie_shake128(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len) {
    if (!out || out_len == 0) {
        return;
    }
    KeccakCtx ctx;
    keccak_init(&ctx, 168u, 0x1Fu);
    keccak_absorb(&ctx, in, in_len);
    keccak_finalize(&ctx);
    keccak_squeeze(&ctx, out, out_len);
    rosie_secure_zero(&ctx, sizeof(ctx));
}

void rosie_shake256(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len) {
    if (!out || out_len == 0) {
        return;
    }
    KeccakCtx ctx;
    keccak_init(&ctx, 136u, 0x1Fu);
    keccak_absorb(&ctx, in, in_len);
    keccak_finalize(&ctx);
    keccak_squeeze(&ctx, out, out_len);
    rosie_secure_zero(&ctx, sizeof(ctx));
}

/* ========================================================================= *
 *  4. RFC 7748 X25519 Montgomery Ladder over GF(2^255 - 19)                 *
 * ========================================================================= */

/* 16-limb radix-2^16 signed field representation (each limb comfortably fits in int64_t). */
typedef int64_t Fe25519[16];

static void fe_zero(Fe25519 o) {
    memset(o, 0, sizeof(Fe25519));
}

static void fe_copy(Fe25519 o, const Fe25519 a) {
    memcpy(o, a, sizeof(Fe25519));
}

static void fe_add(Fe25519 o, const Fe25519 a, const Fe25519 b) {
    for (size_t i = 0; i < 16; i++) {
        o[i] = a[i] + b[i];
    }
}

static void fe_sub(Fe25519 o, const Fe25519 a, const Fe25519 b) {
    for (size_t i = 0; i < 16; i++) {
        o[i] = a[i] - b[i];
    }
}

/* Constant-time radix-2^16 carry propagation with zero signed-shift UB. */
static void fe_carry(Fe25519 o) {
    for (size_t i = 0; i < 16; i++) {
        /* Bias by 2^56 so unsigned shift implements exact Euclidean floor(o[i] / 2^16). */
        uint64_t biased = (uint64_t)o[i] + (1ULL << 56);
        int64_t c = (int64_t)(biased >> 16) - (1LL << 40);
        o[i] -= c * 65536LL;
        if (i < 15) {
            o[i + 1] += c;
        } else {
            /* 2^256 == 38 (mod 2^255 - 19). */
            o[0] += 38LL * c;
        }
    }
}

static void fe_mul(Fe25519 o, const Fe25519 a, const Fe25519 b) {
    int64_t t[31];
    memset(t, 0, sizeof(t));
    for (size_t i = 0; i < 16; i++) {
        for (size_t j = 0; j < 16; j++) {
            t[i + j] += a[i] * b[j];
        }
    }
    for (size_t i = 0; i < 15; i++) {
        t[i] += 38LL * t[i + 16];
    }
    for (size_t i = 0; i < 16; i++) {
        o[i] = t[i];
    }
    fe_carry(o);
    fe_carry(o);
}

static void fe_sq(Fe25519 o, const Fe25519 a) {
    fe_mul(o, a, a);
}

/* Constant-time conditional swap of field elements when `swap` is 1. */
static void fe_cswap(Fe25519 p, Fe25519 q, uint64_t swap) {
    uint64_t mask = 0ULL - (swap & 1ULL);
    for (size_t i = 0; i < 16; i++) {
        uint64_t t = mask & ((uint64_t)p[i] ^ (uint64_t)q[i]);
        p[i] = (int64_t)((uint64_t)p[i] ^ t);
        q[i] = (int64_t)((uint64_t)q[i] ^ t);
    }
}

/* Constant-time conditional select: if `sel == 1`, copy `b` into `a`. */
static void fe_csel(Fe25519 a, const Fe25519 b, uint64_t sel) {
    uint64_t mask = 0ULL - (sel & 1ULL);
    for (size_t i = 0; i < 16; i++) {
        uint64_t t = mask & ((uint64_t)a[i] ^ (uint64_t)b[i]);
        a[i] = (int64_t)((uint64_t)a[i] ^ t);
    }
}

static void fe_unpack(Fe25519 o, const uint8_t in[32]) {
    for (size_t i = 0; i < 16; i++) {
        o[i] = (int64_t)in[2u * i] + ((int64_t)in[2u * i + 1u] << 8);
    }
    /* RFC 7748 Section 5: mask bit 255 of u-coordinate. */
    o[15] &= 0x7FFFLL;
}

static void fe_pack(uint8_t out[32], const Fe25519 n) {
    Fe25519 t, m;
    fe_copy(t, n);
    fe_carry(t);
    fe_carry(t);
    fe_carry(t);

    /* Conditionally subtract p = 2^255 - 19 twice to obtain canonical [0, p-1]. */
    for (int pass = 0; pass < 2; pass++) {
        m[0] = t[0] - 0xFFEDLL;
        int64_t borrow = (int64_t)((uint64_t)m[0] >> 63);
        m[0] = (int64_t)((uint64_t)m[0] & 0xFFFFULL);
        for (size_t i = 1; i < 15; i++) {
            m[i] = t[i] - 0xFFFFLL - borrow;
            borrow = (int64_t)((uint64_t)m[i] >> 63);
            m[i] = (int64_t)((uint64_t)m[i] & 0xFFFFULL);
        }
        m[15] = t[15] - 0x7FFFLL - borrow;
        uint64_t underflow = (uint64_t)m[15] >> 63;
        fe_csel(t, m, 1ULL - underflow);
    }

    for (size_t i = 0; i < 16; i++) {
        out[2u * i]      = (uint8_t)((uint64_t)t[i] & 0xFFu);
        out[2u * i + 1u] = (uint8_t)(((uint64_t)t[i] >> 8) & 0xFFu);
    }
    rosie_secure_zero(t, sizeof(t));
    rosie_secure_zero(m, sizeof(m));
}

/* Compute a^(p-2) = a^(2^255 - 21) mod p via Fermat's Little Theorem. */
static void fe_inv(Fe25519 o, const Fe25519 a) {
    Fe25519 c;
    fe_copy(c, a);
    for (int i = 253; i >= 0; i--) {
        fe_sq(c, c);
        if (i != 2 && i != 4) {
            fe_mul(c, c, a);
        }
    }
    fe_copy(o, c);
    rosie_secure_zero(c, sizeof(c));
}

void rosie_x25519_scalarmult(uint8_t out[32], const uint8_t scalar[32], const uint8_t u_in[32]) {
    if (!out || !scalar || !u_in) {
        return;
    }
    uint8_t e[32];
    memcpy(e, scalar, 32u);
    /* RFC 7748 Section 5 scalar clamping. */
    e[0]  &= 0xF8u;
    e[31] &= 0x7Fu;
    e[31] |= 0x40u;

    Fe25519 x1, x2, z2, x3, z3;
    Fe25519 a, aa, b, bb, ee, c, d, da, cb, tmp, a24;
    fe_unpack(x1, u_in);
    fe_zero(x2); x2[0] = 1;
    fe_zero(z2);
    fe_copy(x3, x1);
    fe_zero(z3); z3[0] = 1;
    fe_zero(a24);
    /* a24 = (486662 - 2) / 4 = 121665 = 0x1DB41. */
    a24[0] = 0xDB41LL;
    a24[1] = 1LL;

    uint64_t swap = 0;
    for (int pos = 254; pos >= 0; pos--) {
        uint64_t bit = ((uint64_t)e[(size_t)pos >> 3] >> ((unsigned int)pos & 7u)) & 1ULL;
        swap ^= bit;
        fe_cswap(x2, x3, swap);
        fe_cswap(z2, z3, swap);
        swap = bit;

        fe_add(a, x2, z2);
        fe_sq(aa, a);
        fe_sub(b, x2, z2);
        fe_sq(bb, b);
        fe_sub(ee, aa, bb);
        fe_add(c, x3, z3);
        fe_sub(d, x3, z3);
        fe_mul(da, d, a);
        fe_mul(cb, c, b);
        fe_add(tmp, da, cb);
        fe_sq(x3, tmp);
        fe_sub(tmp, da, cb);
        fe_sq(z3, tmp);
        fe_mul(z3, z3, x1);
        fe_mul(x2, aa, bb);
        fe_mul(tmp, a24, ee);
        fe_add(tmp, aa, tmp);
        fe_mul(z2, ee, tmp);
    }
    fe_cswap(x2, x3, swap);
    fe_cswap(z2, z3, swap);

    fe_inv(tmp, z2);
    fe_mul(x2, x2, tmp);
    fe_pack(out, x2);

    rosie_secure_zero(e, sizeof(e));
    rosie_secure_zero(x1, sizeof(x1));
    rosie_secure_zero(x2, sizeof(x2));
    rosie_secure_zero(z2, sizeof(z2));
    rosie_secure_zero(x3, sizeof(x3));
    rosie_secure_zero(z3, sizeof(z3));
    rosie_secure_zero(a, sizeof(a));
    rosie_secure_zero(aa, sizeof(aa));
    rosie_secure_zero(b, sizeof(b));
    rosie_secure_zero(bb, sizeof(bb));
    rosie_secure_zero(ee, sizeof(ee));
    rosie_secure_zero(c, sizeof(c));
    rosie_secure_zero(d, sizeof(d));
    rosie_secure_zero(da, sizeof(da));
    rosie_secure_zero(cb, sizeof(cb));
    rosie_secure_zero(tmp, sizeof(tmp));
}

void rosie_x25519_base(uint8_t pk_out[32], const uint8_t sk[32]) {
    static const uint8_t BASEPOINT[32] = { 9u };
    rosie_x25519_scalarmult(pk_out, sk, BASEPOINT);
}

bool rosie_x25519_keygen(uint8_t pk_out[32], uint8_t sk_out[32]) {
    if (!pk_out || !sk_out) {
        return false;
    }
    if (!rosie_csprng(sk_out, ROSIE_X25519_KEY_BYTES)) {
        return false;
    }
    rosie_x25519_base(pk_out, sk_out);
    return true;
}

/* ========================================================================= *
 *  5. NIST FIPS 203 ML-KEM-768 (k=3, n=256, q=3329, eta1=2, eta2=2)         *
 * ========================================================================= */

#define MLKEM_K 3u
#define MLKEM_N 256u
#define MLKEM_Q 3329

/* zetas_mont[i] = (17^BitRev7(i) * 2^16) mod 3329 in centered [-1664, 1664]. */
static const int16_t MLKEM_ZETAS_MONT[128] = {
    -1044,  -758,  -359, -1517,  1493,  1422,   287,   202,
     -171,   622,  1577,   182,   962, -1202, -1474,  1468,
      573, -1325,   264,   383,  -829,  1458, -1602,  -130,
     -681,  1017,   732,   608, -1542,   411,  -205, -1571,
     1223,   652,  -552,  1015, -1293,  1491,  -282, -1544,
      516,    -8,  -320,  -666, -1618, -1162,   126,  1469,
     -853,   -90,  -271,   830,   107, -1421,  -247,  -951,
     -398,   961, -1508,  -725,   448, -1065,   677, -1275,
    -1103,   430,   555,   843, -1251,   871,  1550,   105,
      422,   587,   177,  -235,  -291,  -460,  1574,  1653,
     -246,   778,  1159,  -147,  -777,  1483,  -602,  1119,
    -1590,   644,  -872,   349,   418,   329,  -156,   -75,
      817,  1097,   603,   610,  1322, -1285, -1465,   384,
    -1215,  -136,  1218, -1335,  -874,   220, -1187, -1659,
    -1185, -1530, -1278,   794, -1510,  -854,  -870,   478,
     -108,  -308,   996,   991,   958, -1460,  1522,  1628
};

typedef struct {
    int16_t coeffs[MLKEM_N];
} MlkemPoly;

/* Montgomery reduction: returns r == a * 2^-16 (mod 3329), constant-time, zero UB. */
static int16_t mlkem_mont_reduce(int32_t a) {
    /* 62209 == -3327 == q^-1 (mod 2^16). */
    uint16_t u = (uint16_t)((uint32_t)a * 62209u);
    int32_t t = (int32_t)u - (int32_t)((u & 0x8000u) << 1);
    int64_t diff = (int64_t)a - (int64_t)t * (int64_t)MLKEM_Q;
    int64_t res = (int64_t)(((uint64_t)(diff + (1LL << 40))) >> 16) - (1LL << 24);
    return (int16_t)res;
}

static int16_t mlkem_fqmul(int16_t a, int16_t b) {
    return mlkem_mont_reduce((int32_t)a * (int32_t)b);
}

/* Barrett reduction: maps any int16_t into centered [-1664, 1664] mod 3329. */
static int16_t mlkem_barrett_reduce(int16_t a) {
    int64_t prod = 20159LL * (int64_t)a + (1LL << 25);
    int64_t q_est = (int64_t)(((uint64_t)(prod + (1LL << 50))) >> 26) - (1LL << 24);
    return (int16_t)((int64_t)a - q_est * (int64_t)MLKEM_Q);
}

/* Canonical reduction into [0, 3328] in constant time. */
static uint16_t mlkem_canon_q(int16_t a) {
    int32_t r = (int32_t)mlkem_barrett_reduce(a);
    r += (int32_t)((uint32_t)r >> 31) * MLKEM_Q;
    r -= MLKEM_Q;
    r += (int32_t)((uint32_t)r >> 31) * MLKEM_Q;
    return (uint16_t)r;
}

/* FIPS 203 Algorithm 9: Forward NTT (standard-domain in & out). */
static void mlkem_ntt(MlkemPoly *p) {
    size_t k = 1;
    for (size_t len = 128; len >= 2; len >>= 1) {
        for (size_t start = 0; start < MLKEM_N; start += 2u * len) {
            int16_t zeta = MLKEM_ZETAS_MONT[k++];
            for (size_t j = start; j < start + len; j++) {
                int16_t t = mlkem_fqmul(zeta, p->coeffs[j + len]);
                p->coeffs[j + len] = (int16_t)(p->coeffs[j] - t);
                p->coeffs[j]       = (int16_t)(p->coeffs[j] + t);
            }
        }
    }
    for (size_t i = 0; i < MLKEM_N; i++) {
        p->coeffs[i] = mlkem_barrett_reduce(p->coeffs[i]);
    }
}

/* FIPS 203 Algorithm 10: Inverse NTT (standard-domain in & out). */
static void mlkem_invntt(MlkemPoly *p) {
    size_t k = 127;
    for (size_t len = 2; len <= 128; len <<= 1) {
        for (size_t start = 0; start < MLKEM_N; start += 2u * len) {
            int16_t zeta = MLKEM_ZETAS_MONT[k--];
            for (size_t j = start; j < start + len; j++) {
                int16_t t = p->coeffs[j];
                p->coeffs[j]       = mlkem_barrett_reduce((int16_t)(t + p->coeffs[j + len]));
                p->coeffs[j + len] = mlkem_fqmul(zeta, (int16_t)(p->coeffs[j + len] - t));
            }
        }
    }
    /* Multiply by 128^-1 mod q: fqmul(x, 512) == x * 512 * 2^-16 == x * 128^-1 (mod q). */
    for (size_t i = 0; i < MLKEM_N; i++) {
        p->coeffs[i] = mlkem_fqmul(p->coeffs[i], 512);
    }
}

/* FIPS 203 Algorithms 11 & 12: Multiply two NTT polynomials, accumulating (a*b)*R^-1. */
static void mlkem_basemul_acc(MlkemPoly *acc, const MlkemPoly *a, const MlkemPoly *b) {
    for (size_t i = 0; i < 64; i++) {
        int16_t g = MLKEM_ZETAS_MONT[64u + i];
        size_t idx0 = 4u * i;
        size_t idx1 = idx0 + 2u;

        /* Pair 2*i with +gamma */
        int16_t c0 = mlkem_fqmul(a->coeffs[idx0 + 1], b->coeffs[idx0 + 1]);
        c0 = mlkem_fqmul(c0, g);
        c0 = (int16_t)(c0 + mlkem_fqmul(a->coeffs[idx0], b->coeffs[idx0]));
        int16_t c1 = (int16_t)(mlkem_fqmul(a->coeffs[idx0], b->coeffs[idx0 + 1]) +
                               mlkem_fqmul(a->coeffs[idx0 + 1], b->coeffs[idx0]));
        acc->coeffs[idx0]     = (int16_t)(acc->coeffs[idx0] + c0);
        acc->coeffs[idx0 + 1] = (int16_t)(acc->coeffs[idx0 + 1] + c1);

        /* Pair 2*i + 1 with -gamma */
        int16_t d0 = mlkem_fqmul(a->coeffs[idx1 + 1], b->coeffs[idx1 + 1]);
        d0 = mlkem_fqmul(d0, (int16_t)(-g));
        d0 = (int16_t)(d0 + mlkem_fqmul(a->coeffs[idx1], b->coeffs[idx1]));
        int16_t d1 = (int16_t)(mlkem_fqmul(a->coeffs[idx1], b->coeffs[idx1 + 1]) +
                               mlkem_fqmul(a->coeffs[idx1 + 1], b->coeffs[idx1]));
        acc->coeffs[idx1]     = (int16_t)(acc->coeffs[idx1] + d0);
        acc->coeffs[idx1 + 1] = (int16_t)(acc->coeffs[idx1 + 1] + d1);
    }
}

/* Inner product of length-k NTT vectors, returning standard-domain NTT polynomial. */
static void mlkem_polyvec_dot(MlkemPoly *out, const MlkemPoly a[MLKEM_K], const MlkemPoly b[MLKEM_K]) {
    memset(out, 0, sizeof(*out));
    for (size_t i = 0; i < MLKEM_K; i++) {
        mlkem_basemul_acc(out, &a[i], &b[i]);
    }
    /* Cancel the R^-1 factor from basemul via R^2 mod 3329 = 1353. */
    for (size_t i = 0; i < MLKEM_N; i++) {
        out->coeffs[i] = mlkem_fqmul(mlkem_barrett_reduce(out->coeffs[i]), 1353);
    }
}

/* Constant-time Compress_d(x) using exact Barrett multiplier ceil(2^36 / 3329) = 20642679. */
static uint16_t mlkem_compress(uint16_t x, unsigned int d) {
    uint64_t num = ((uint64_t)x << d) + 1664ULL;
    uint64_t q_div = (num * 20642679ULL) >> 36;
    return (uint16_t)(q_div & ((1ULL << d) - 1ULL));
}

static int16_t mlkem_decompress(uint16_t y, unsigned int d) {
    return (int16_t)(((uint32_t)MLKEM_Q * (uint32_t)y + (1u << (d - 1u))) >> d);
}

/* FIPS 203 Algorithm 7: SampleNTT from SHAKE128(rho || b1 || b2). */
static void mlkem_sample_ntt(MlkemPoly *out, const uint8_t rho[32], uint8_t b1, uint8_t b2) {
    uint8_t seed[34];
    memcpy(seed, rho, 32u);
    seed[32] = b1;
    seed[33] = b2;

    KeccakCtx xof;
    keccak_init(&xof, 168u, 0x1Fu);
    keccak_absorb(&xof, seed, sizeof(seed));
    keccak_finalize(&xof);

    size_t j = 0;
    uint8_t buf[3];
    while (j < MLKEM_N) {
        keccak_squeeze(&xof, buf, 3u);
        uint16_t d1 = (uint16_t)buf[0] | (uint16_t)(((uint16_t)(buf[1] & 0x0Fu)) << 8);
        uint16_t d2 = (uint16_t)(buf[1] >> 4) | (uint16_t)(((uint16_t)buf[2]) << 4);
        if (d1 < MLKEM_Q) {
            out->coeffs[j++] = (int16_t)d1;
        }
        if (d2 < MLKEM_Q && j < MLKEM_N) {
            out->coeffs[j++] = (int16_t)d2;
        }
    }
    rosie_secure_zero(&xof, sizeof(xof));
    rosie_secure_zero(seed, sizeof(seed));
}

/* FIPS 203 Algorithm 8: SamplePolyCBD_2(PRF_2(sigma, nonce)). */
static void mlkem_sample_cbd2(MlkemPoly *out, const uint8_t seed[32], uint8_t nonce) {
    uint8_t prf_in[33];
    uint8_t buf[128];
    memcpy(prf_in, seed, 32u);
    prf_in[32] = nonce;
    rosie_shake256(prf_in, sizeof(prf_in), buf, sizeof(buf));

    for (size_t i = 0; i < 32; i++) {
        uint32_t t = load32_le(buf + 4u * i);
        uint32_t d = (t & 0x55555555u) + ((t >> 1) & 0x55555555u);
        for (size_t j = 0; j < 8; j++) {
            uint32_t a = (d >> (4u * j)) & 0x3u;
            uint32_t b = (d >> (4u * j + 2u)) & 0x3u;
            out->coeffs[8u * i + j] = (int16_t)((int32_t)a - (int32_t)b);
        }
    }
    rosie_secure_zero(prf_in, sizeof(prf_in));
    rosie_secure_zero(buf, sizeof(buf));
}

/* ByteEncode_12 (384 bytes per polynomial). */
static void mlkem_encode12(uint8_t out[384], const MlkemPoly *p) {
    for (size_t i = 0; i < 128; i++) {
        uint16_t t0 = mlkem_canon_q(p->coeffs[2u * i]);
        uint16_t t1 = mlkem_canon_q(p->coeffs[2u * i + 1u]);
        out[3u * i]      = (uint8_t)(t0 & 0xFFu);
        out[3u * i + 1u] = (uint8_t)((t0 >> 8) | ((t1 & 0x0Fu) << 4));
        out[3u * i + 2u] = (uint8_t)(t1 >> 4);
    }
}

/* ByteDecode_12 with optional strict FIPS 203 Section 7.2 modulus check (< 3329). */
static bool mlkem_decode12(MlkemPoly *out, const uint8_t in[384], bool check_mod) {
    for (size_t i = 0; i < 128; i++) {
        uint16_t t0 = (uint16_t)in[3u * i] | (uint16_t)(((uint16_t)(in[3u * i + 1u] & 0x0Fu)) << 8);
        uint16_t t1 = (uint16_t)(in[3u * i + 1u] >> 4) | (uint16_t)(((uint16_t)in[3u * i + 2u]) << 4);
        if (check_mod && (t0 >= MLKEM_Q || t1 >= MLKEM_Q)) {
            return false;
        }
        out->coeffs[2u * i]      = (int16_t)t0;
        out->coeffs[2u * i + 1u] = (int16_t)t1;
    }
    return true;
}

/* ByteEncode_10(Compress_10(p)) -> 320 bytes. */
static void mlkem_encode10_compress(uint8_t out[320], const MlkemPoly *p) {
    for (size_t i = 0; i < 64; i++) {
        uint16_t t[4];
        for (size_t j = 0; j < 4; j++) {
            t[j] = mlkem_compress(mlkem_canon_q(p->coeffs[4u * i + j]), 10u);
        }
        out[5u * i]      = (uint8_t)(t[0] & 0xFFu);
        out[5u * i + 1u] = (uint8_t)((t[0] >> 8) | ((t[1] & 0x3Fu) << 2));
        out[5u * i + 2u] = (uint8_t)((t[1] >> 6) | ((t[2] & 0x0Fu) << 4));
        out[5u * i + 3u] = (uint8_t)((t[2] >> 4) | ((t[3] & 0x03u) << 6));
        out[5u * i + 4u] = (uint8_t)(t[3] >> 2);
    }
}

/* Decompress_10(ByteDecode_10(in)) <- 320 bytes. */
static void mlkem_decode10_decompress(MlkemPoly *out, const uint8_t in[320]) {
    for (size_t i = 0; i < 64; i++) {
        uint16_t t0 = (uint16_t)in[5u * i] | (uint16_t)(((uint16_t)(in[5u * i + 1u] & 0x03u)) << 8);
        uint16_t t1 = (uint16_t)(in[5u * i + 1u] >> 2) | (uint16_t)(((uint16_t)(in[5u * i + 2u] & 0x0Fu)) << 6);
        uint16_t t2 = (uint16_t)(in[5u * i + 2u] >> 4) | (uint16_t)(((uint16_t)(in[5u * i + 3u] & 0x3Fu)) << 4);
        uint16_t t3 = (uint16_t)(in[5u * i + 3u] >> 6) | (uint16_t)(((uint16_t)in[5u * i + 4u]) << 2);
        out->coeffs[4u * i]      = mlkem_decompress(t0, 10u);
        out->coeffs[4u * i + 1u] = mlkem_decompress(t1, 10u);
        out->coeffs[4u * i + 2u] = mlkem_decompress(t2, 10u);
        out->coeffs[4u * i + 3u] = mlkem_decompress(t3, 10u);
    }
}

/* ByteEncode_4(Compress_4(p)) -> 128 bytes. */
static void mlkem_encode4_compress(uint8_t out[128], const MlkemPoly *p) {
    for (size_t i = 0; i < 128; i++) {
        uint16_t t0 = mlkem_compress(mlkem_canon_q(p->coeffs[2u * i]), 4u);
        uint16_t t1 = mlkem_compress(mlkem_canon_q(p->coeffs[2u * i + 1u]), 4u);
        out[i] = (uint8_t)(t0 | (t1 << 4));
    }
}

/* Decompress_4(ByteDecode_4(in)) <- 128 bytes. */
static void mlkem_decode4_decompress(MlkemPoly *out, const uint8_t in[128]) {
    for (size_t i = 0; i < 128; i++) {
        out->coeffs[2u * i]      = mlkem_decompress((uint16_t)(in[i] & 0x0Fu), 4u);
        out->coeffs[2u * i + 1u] = mlkem_decompress((uint16_t)(in[i] >> 4), 4u);
    }
}

/* ByteEncode_1(Compress_1(p)) -> 32 bytes. */
static void mlkem_poly_to_msg(uint8_t msg[32], const MlkemPoly *p) {
    for (size_t i = 0; i < 32; i++) {
        uint8_t b = 0;
        for (size_t j = 0; j < 8; j++) {
            uint16_t bit = mlkem_compress(mlkem_canon_q(p->coeffs[8u * i + j]), 1u);
            b |= (uint8_t)(bit << j);
        }
        msg[i] = b;
    }
}

/* Decompress_1(ByteDecode_1(msg)) <- 32 bytes. */
static void mlkem_poly_from_msg(MlkemPoly *out, const uint8_t msg[32]) {
    for (size_t i = 0; i < 32; i++) {
        for (size_t j = 0; j < 8; j++) {
            uint16_t bit = (uint16_t)((msg[i] >> j) & 1u);
            out->coeffs[8u * i + j] = mlkem_decompress(bit, 1u);
        }
    }
}

/* FIPS 203 Algorithm 13: K-PKE.KeyGen(d). */
static void mlkem_kpke_keygen(uint8_t ek_pke[ROSIE_MLKEM768_PK_BYTES],
                              uint8_t dk_pke[384u * MLKEM_K],
                              const uint8_t d[32]) {
    /* FIPS 203 Final domain separation: G(d || k) with k = 3. */
    uint8_t d_k[33];
    uint8_t g_out[64];
    memcpy(d_k, d, 32u);
    d_k[32] = (uint8_t)MLKEM_K;
    rosie_sha3_512(d_k, sizeof(d_k), g_out);
    const uint8_t *rho   = g_out;
    const uint8_t *sigma = g_out + 32u;

    MlkemPoly s_hat[MLKEM_K];
    MlkemPoly e_hat[MLKEM_K];
    MlkemPoly a_row[MLKEM_K];
    MlkemPoly t_i;
    uint8_t nonce = 0;

    for (size_t i = 0; i < MLKEM_K; i++) {
        mlkem_sample_cbd2(&s_hat[i], sigma, nonce++);
        mlkem_ntt(&s_hat[i]);
    }
    for (size_t i = 0; i < MLKEM_K; i++) {
        mlkem_sample_cbd2(&e_hat[i], sigma, nonce++);
        mlkem_ntt(&e_hat[i]);
    }

    for (size_t i = 0; i < MLKEM_K; i++) {
        for (size_t j = 0; j < MLKEM_K; j++) {
            /* FIPS 203 Alg 13 line 7: A_hat[i, j] = SampleNTT(rho || j || i). */
            mlkem_sample_ntt(&a_row[j], rho, (uint8_t)j, (uint8_t)i);
        }
        mlkem_polyvec_dot(&t_i, a_row, s_hat);
        for (size_t c = 0; c < MLKEM_N; c++) {
            t_i.coeffs[c] = (int16_t)(t_i.coeffs[c] + e_hat[i].coeffs[c]);
        }
        mlkem_encode12(ek_pke + 384u * i, &t_i);
        mlkem_encode12(dk_pke + 384u * i, &s_hat[i]);
    }
    memcpy(ek_pke + 384u * MLKEM_K, rho, 32u);

    rosie_secure_zero(d_k, sizeof(d_k));
    rosie_secure_zero(g_out, sizeof(g_out));
    rosie_secure_zero(s_hat, sizeof(s_hat));
    rosie_secure_zero(e_hat, sizeof(e_hat));
    rosie_secure_zero(a_row, sizeof(a_row));
    rosie_secure_zero(&t_i, sizeof(t_i));
}

/* FIPS 203 Algorithm 14: K-PKE.Encrypt(ek_pke, m, r). Assumes ek_pke already validated. */
static bool mlkem_kpke_encrypt(uint8_t ct[ROSIE_MLKEM768_CT_BYTES],
                               const uint8_t ek_pke[ROSIE_MLKEM768_PK_BYTES],
                               const uint8_t m[32],
                               const uint8_t r[32]) {
    MlkemPoly t_hat[MLKEM_K];
    for (size_t i = 0; i < MLKEM_K; i++) {
        if (!mlkem_decode12(&t_hat[i], ek_pke + 384u * i, true)) {
            rosie_secure_zero(t_hat, sizeof(t_hat));
            return false;
        }
    }
    const uint8_t *rho = ek_pke + 384u * MLKEM_K;

    MlkemPoly y_hat[MLKEM_K];
    MlkemPoly e1, e2, a_row[MLKEM_K], u_i, v, mu;
    uint8_t nonce = 0;

    for (size_t i = 0; i < MLKEM_K; i++) {
        mlkem_sample_cbd2(&y_hat[i], r, nonce++);
        mlkem_ntt(&y_hat[i]);
    }

    /* Compute u = InvNTT(A^T * y_hat) + e1 and encode c1. */
    for (size_t i = 0; i < MLKEM_K; i++) {
        for (size_t j = 0; j < MLKEM_K; j++) {
            /* A_hat^T[i, j] = A_hat[j, i] = SampleNTT(rho || i || j). */
            mlkem_sample_ntt(&a_row[j], rho, (uint8_t)i, (uint8_t)j);
        }
        mlkem_polyvec_dot(&u_i, a_row, y_hat);
        mlkem_invntt(&u_i);
        mlkem_sample_cbd2(&e1, r, nonce++);
        for (size_t c = 0; c < MLKEM_N; c++) {
            u_i.coeffs[c] = (int16_t)(u_i.coeffs[c] + e1.coeffs[c]);
        }
        mlkem_encode10_compress(ct + 320u * i, &u_i);
    }

    /* Compute v = InvNTT(t_hat^T * y_hat) + e2 + mu and encode c2. */
    mlkem_sample_cbd2(&e2, r, nonce++);
    mlkem_polyvec_dot(&v, t_hat, y_hat);
    mlkem_invntt(&v);
    mlkem_poly_from_msg(&mu, m);
    for (size_t c = 0; c < MLKEM_N; c++) {
        v.coeffs[c] = (int16_t)(v.coeffs[c] + e2.coeffs[c] + mu.coeffs[c]);
    }
    mlkem_encode4_compress(ct + 320u * MLKEM_K, &v);

    rosie_secure_zero(t_hat, sizeof(t_hat));
    rosie_secure_zero(y_hat, sizeof(y_hat));
    rosie_secure_zero(&e1, sizeof(e1));
    rosie_secure_zero(&e2, sizeof(e2));
    rosie_secure_zero(a_row, sizeof(a_row));
    rosie_secure_zero(&u_i, sizeof(u_i));
    rosie_secure_zero(&v, sizeof(v));
    rosie_secure_zero(&mu, sizeof(mu));
    return true;
}

/* FIPS 203 Algorithm 15: K-PKE.Decrypt(dk_pke, ct). */
static void mlkem_kpke_decrypt(uint8_t m_out[32],
                               const uint8_t dk_pke[384u * MLKEM_K],
                               const uint8_t ct[ROSIE_MLKEM768_CT_BYTES]) {
    MlkemPoly u_hat[MLKEM_K];
    MlkemPoly s_hat[MLKEM_K];
    MlkemPoly v, su, w;

    for (size_t i = 0; i < MLKEM_K; i++) {
        mlkem_decode10_decompress(&u_hat[i], ct + 320u * i);
        mlkem_ntt(&u_hat[i]);
        (void)mlkem_decode12(&s_hat[i], dk_pke + 384u * i, false);
    }
    mlkem_decode4_decompress(&v, ct + 320u * MLKEM_K);

    mlkem_polyvec_dot(&su, s_hat, u_hat);
    mlkem_invntt(&su);
    for (size_t c = 0; c < MLKEM_N; c++) {
        w.coeffs[c] = (int16_t)(v.coeffs[c] - su.coeffs[c]);
    }
    mlkem_poly_to_msg(m_out, &w);

    rosie_secure_zero(u_hat, sizeof(u_hat));
    rosie_secure_zero(s_hat, sizeof(s_hat));
    rosie_secure_zero(&v, sizeof(v));
    rosie_secure_zero(&su, sizeof(su));
    rosie_secure_zero(&w, sizeof(w));
}

/* FIPS 203 Algorithm 16: ML-KEM.KeyGen_internal(d, z). */
bool rosie_mlkem768_keygen_derand(uint8_t pk_out[ROSIE_MLKEM768_PK_BYTES],
                                  uint8_t sk_out[ROSIE_MLKEM768_SK_BYTES],
                                  const uint8_t d[32],
                                  const uint8_t z[32]) {
    if (!pk_out || !sk_out || !d || !z) {
        return false;
    }
    /* sk layout: dk_PKE(1152) || ek_PKE(1184) || H(ek)(32) || z(32) = 2400 bytes. */
    mlkem_kpke_keygen(pk_out, sk_out, d);
    memcpy(sk_out + 1152u, pk_out, ROSIE_MLKEM768_PK_BYTES);
    rosie_sha3_256(pk_out, ROSIE_MLKEM768_PK_BYTES, sk_out + 1152u + ROSIE_MLKEM768_PK_BYTES);
    memcpy(sk_out + 1152u + ROSIE_MLKEM768_PK_BYTES + 32u, z, 32u);
    return true;
}

/* FIPS 203 Algorithm 17: ML-KEM.Encaps_internal(ek, m). */
bool rosie_mlkem768_encaps_derand(uint8_t ct_out[ROSIE_MLKEM768_CT_BYTES],
                                  uint8_t ss_out[ROSIE_MLKEM768_SS_BYTES],
                                  const uint8_t pk[ROSIE_MLKEM768_PK_BYTES],
                                  const uint8_t m[32]) {
    if (!ct_out || !ss_out || !pk || !m) {
        return false;
    }
    /* Validate ek modulus (FIPS 203 Section 7.2) before deriving coins. */
    MlkemPoly check;
    for (size_t i = 0; i < MLKEM_K; i++) {
        if (!mlkem_decode12(&check, pk + 384u * i, true)) {
            rosie_secure_zero(&check, sizeof(check));
            return false;
        }
    }
    rosie_secure_zero(&check, sizeof(check));

    /* (K, r) = G(m || H(ek)). */
    uint8_t mh[64];
    uint8_t kr[64];
    memcpy(mh, m, 32u);
    rosie_sha3_256(pk, ROSIE_MLKEM768_PK_BYTES, mh + 32u);
    rosie_sha3_512(mh, sizeof(mh), kr);

    bool ok = mlkem_kpke_encrypt(ct_out, pk, m, kr + 32u);
    if (ok) {
        memcpy(ss_out, kr, ROSIE_MLKEM768_SS_BYTES);
    }
    rosie_secure_zero(mh, sizeof(mh));
    rosie_secure_zero(kr, sizeof(kr));
    return ok;
}

bool rosie_mlkem768_keygen(uint8_t pk_out[ROSIE_MLKEM768_PK_BYTES],
                           uint8_t sk_out[ROSIE_MLKEM768_SK_BYTES]) {
    if (!pk_out || !sk_out) {
        return false;
    }
    uint8_t dz[64];
    if (!rosie_csprng(dz, sizeof(dz))) {
        return false;
    }
    bool ok = rosie_mlkem768_keygen_derand(pk_out, sk_out, dz, dz + 32u);
    rosie_secure_zero(dz, sizeof(dz));
    return ok;
}

bool rosie_mlkem768_encaps(uint8_t ct_out[ROSIE_MLKEM768_CT_BYTES],
                           uint8_t ss_out[ROSIE_MLKEM768_SS_BYTES],
                           const uint8_t pk[ROSIE_MLKEM768_PK_BYTES]) {
    if (!ct_out || !ss_out || !pk) {
        return false;
    }
    uint8_t m[32];
    if (!rosie_csprng(m, sizeof(m))) {
        return false;
    }
    bool ok = rosie_mlkem768_encaps_derand(ct_out, ss_out, pk, m);
    rosie_secure_zero(m, sizeof(m));
    return ok;
}

/* FIPS 203 Algorithm 18: ML-KEM.Decaps_internal(dk, c) with constant-time implicit rejection. */
bool rosie_mlkem768_decaps(uint8_t ss_out[ROSIE_MLKEM768_SS_BYTES],
                           const uint8_t ct[ROSIE_MLKEM768_CT_BYTES],
                           const uint8_t sk[ROSIE_MLKEM768_SK_BYTES]) {
    if (!ss_out || !ct || !sk) {
        return false;
    }
    const uint8_t *dk_pke = sk;
    const uint8_t *ek_pke = sk + 1152u;
    const uint8_t *h      = sk + 1152u + ROSIE_MLKEM768_PK_BYTES;
    const uint8_t *z      = sk + 1152u + ROSIE_MLKEM768_PK_BYTES + 32u;

    /* FIPS 203 Section 7.3 decapsulation key hash check: H(ek_pke) == h. */
    uint8_t h_check[32];
    rosie_sha3_256(ek_pke, ROSIE_MLKEM768_PK_BYTES, h_check);
    bool h_ok = rosie_ct_memeq(h_check, h, 32u);
    rosie_secure_zero(h_check, sizeof(h_check));
    if (!h_ok) {
        return false;
    }

    /* 1. m' = K-PKE.Decrypt(dk_pke, c). */
    uint8_t m_prime[32];
    mlkem_kpke_decrypt(m_prime, dk_pke, ct);

    /* 2. (K', r') = G(m' || h). */
    uint8_t mh[64];
    uint8_t kr[64];
    memcpy(mh, m_prime, 32u);
    memcpy(mh + 32u, h, 32u);
    rosie_sha3_512(mh, sizeof(mh), kr);

    /* 3. K_bar = J(z || c) = SHAKE256(z || c, 32). */
    uint8_t k_bar[32];
    KeccakCtx jctx;
    keccak_init(&jctx, 136u, 0x1Fu);
    keccak_absorb(&jctx, z, 32u);
    keccak_absorb(&jctx, ct, ROSIE_MLKEM768_CT_BYTES);
    keccak_finalize(&jctx);
    keccak_squeeze(&jctx, k_bar, sizeof(k_bar));
    rosie_secure_zero(&jctx, sizeof(jctx));

    /* 4. c' = K-PKE.Encrypt(ek_pke, m', r'). */
    uint8_t c_prime[ROSIE_MLKEM768_CT_BYTES];
    bool enc_ok = mlkem_kpke_encrypt(c_prime, ek_pke, m_prime, kr + 32u);
    if (!enc_ok) {
        rosie_secure_zero(m_prime, sizeof(m_prime));
        rosie_secure_zero(mh, sizeof(mh));
        rosie_secure_zero(kr, sizeof(kr));
        rosie_secure_zero(k_bar, sizeof(k_bar));
        rosie_secure_zero(c_prime, sizeof(c_prime));
        return false;
    }

    /* 5. Constant-time select: if c == c' output K', else output K_bar. */
    uint8_t diff = 0;
    for (size_t i = 0; i < ROSIE_MLKEM768_CT_BYTES; i++) {
        diff |= (uint8_t)(ct[i] ^ c_prime[i]);
    }
    volatile uint32_t vdiff = (uint32_t)diff;
    uint32_t d32 = vdiff;
    uint32_t nz = (d32 | (0u - d32)) >> 31; /* 1 if mismatch, 0 if match */
    uint8_t mask = (uint8_t)(0u - nz);      /* 0xFF if mismatch, 0x00 if match */
    for (size_t i = 0; i < ROSIE_MLKEM768_SS_BYTES; i++) {
        ss_out[i] = (uint8_t)((kr[i] & (uint8_t)(~mask)) | (k_bar[i] & mask));
    }

    rosie_secure_zero(m_prime, sizeof(m_prime));
    rosie_secure_zero(mh, sizeof(mh));
    rosie_secure_zero(kr, sizeof(kr));
    rosie_secure_zero(k_bar, sizeof(k_bar));
    rosie_secure_zero(c_prime, sizeof(c_prime));
    return true;
}

/* ========================================================================= *
 *  6. Hybrid PQ Key Agreement (X25519 || ML-KEM-768 -> HKDF-SHA-256)        *
 * ========================================================================= */

static const uint8_t HYBRID_HKDF_INFO[] = "rosie-pq-hybrid-x25519-mlkem768-v1";

bool rosie_pq_hybrid_keygen(uint8_t pk_out[ROSIE_HYBRID_PK_BYTES],
                            uint8_t sk_out[ROSIE_HYBRID_SK_BYTES]) {
    if (!pk_out || !sk_out) {
        return false;
    }
    if (!rosie_x25519_keygen(pk_out, sk_out)) {
        return false;
    }
    if (!rosie_mlkem768_keygen(pk_out + ROSIE_X25519_KEY_BYTES,
                               sk_out + ROSIE_X25519_KEY_BYTES)) {
        rosie_secure_zero(sk_out, ROSIE_HYBRID_SK_BYTES);
        return false;
    }
    return true;
}

bool rosie_pq_hybrid_encaps(uint8_t ct_out[ROSIE_HYBRID_CT_BYTES],
                            uint8_t ss_out[ROSIE_HYBRID_SS_BYTES],
                            const uint8_t peer_pk[ROSIE_HYBRID_PK_BYTES],
                            const uint8_t *context_opt, size_t context_len) {
    if (!ct_out || !ss_out || !peer_pk || (context_len > 0 && !context_opt)) {
        return false;
    }

    uint8_t eph_sk[ROSIE_X25519_KEY_BYTES];
    uint8_t ikm[64];
    uint8_t salt[ROSIE_SHA256_BYTES];
    bool ok = false;

    if (!rosie_x25519_keygen(ct_out, eph_sk)) {
        goto cleanup;
    }
    rosie_x25519_scalarmult(ikm, eph_sk, peer_pk);
    /* Reject low-order / all-zero X25519 shared secrets (RFC 7748 Section 6.1). */
    if (ct_is_all_zero32(ikm)) {
        goto cleanup;
    }
    if (!rosie_mlkem768_encaps(ct_out + ROSIE_X25519_KEY_BYTES,
                               ikm + ROSIE_X25519_KEY_BYTES,
                               peer_pk + ROSIE_X25519_KEY_BYTES)) {
        goto cleanup;
    }

    /* salt = SHA256(peer_pk || ct || context_opt). */
    Sha256Ctx sctx;
    sha256_init(&sctx);
    sha256_update(&sctx, peer_pk, ROSIE_HYBRID_PK_BYTES);
    sha256_update(&sctx, ct_out, ROSIE_HYBRID_CT_BYTES);
    if (context_opt && context_len > 0) {
        sha256_update(&sctx, context_opt, context_len);
    }
    sha256_final(&sctx, salt);

    ok = rosie_hkdf_sha256(salt, sizeof(salt), ikm, sizeof(ikm),
                           HYBRID_HKDF_INFO, sizeof(HYBRID_HKDF_INFO) - 1u,
                           ss_out, ROSIE_HYBRID_SS_BYTES);

cleanup:
    rosie_secure_zero(eph_sk, sizeof(eph_sk));
    rosie_secure_zero(ikm, sizeof(ikm));
    rosie_secure_zero(salt, sizeof(salt));
    if (!ok) {
        rosie_secure_zero(ss_out, ROSIE_HYBRID_SS_BYTES);
    }
    return ok;
}

bool rosie_pq_hybrid_decaps(uint8_t ss_out[ROSIE_HYBRID_SS_BYTES],
                            const uint8_t ct[ROSIE_HYBRID_CT_BYTES],
                            const uint8_t self_sk[ROSIE_HYBRID_SK_BYTES],
                            const uint8_t *context_opt, size_t context_len) {
    if (!ss_out || !ct || !self_sk || (context_len > 0 && !context_opt)) {
        return false;
    }

    uint8_t ikm[64];
    uint8_t self_x25519_pk[ROSIE_X25519_KEY_BYTES];
    uint8_t salt[ROSIE_SHA256_BYTES];
    bool ok = false;

    rosie_x25519_scalarmult(ikm, self_sk, ct);
    /* Reject low-order / all-zero X25519 shared secrets (RFC 7748 Section 6.1). */
    if (ct_is_all_zero32(ikm)) {
        goto cleanup;
    }
    if (!rosie_mlkem768_decaps(ikm + ROSIE_X25519_KEY_BYTES,
                               ct + ROSIE_X25519_KEY_BYTES,
                               self_sk + ROSIE_X25519_KEY_BYTES)) {
        goto cleanup;
    }

    /* Reconstruct self_pk = x25519_base(self_x25519_sk) || mlkem_ek (at sk+32+1152). */
    rosie_x25519_base(self_x25519_pk, self_sk);
    const uint8_t *self_mlkem_pk = self_sk + ROSIE_X25519_KEY_BYTES + 1152u;

    Sha256Ctx sctx;
    sha256_init(&sctx);
    sha256_update(&sctx, self_x25519_pk, ROSIE_X25519_KEY_BYTES);
    sha256_update(&sctx, self_mlkem_pk, ROSIE_MLKEM768_PK_BYTES);
    sha256_update(&sctx, ct, ROSIE_HYBRID_CT_BYTES);
    if (context_opt && context_len > 0) {
        sha256_update(&sctx, context_opt, context_len);
    }
    sha256_final(&sctx, salt);

    ok = rosie_hkdf_sha256(salt, sizeof(salt), ikm, sizeof(ikm),
                           HYBRID_HKDF_INFO, sizeof(HYBRID_HKDF_INFO) - 1u,
                           ss_out, ROSIE_HYBRID_SS_BYTES);

cleanup:
    rosie_secure_zero(ikm, sizeof(ikm));
    rosie_secure_zero(self_x25519_pk, sizeof(self_x25519_pk));
    rosie_secure_zero(salt, sizeof(salt));
    if (!ok) {
        rosie_secure_zero(ss_out, ROSIE_HYBRID_SS_BYTES);
    }
    return ok;
}

/* ========================================================================= *
 *  7. NIST SP 800-38D AES-256-GCM & Authenticated `RSE1` Envelope           *
 * ========================================================================= */

/* Constant-time bitsliced GF(2^8) AES S-Box (zero table lookups, zero secret-dependent branches).
 * Computes x^254 in GF(2^8) = GF(2)[x]/(x^8 + x^4 + x^3 + x + 1) across 16 bytes in parallel
 * using uint16_t bit-planes, followed by the FIPS 197 affine transformation (+ 0x63). */
static void aes_gf256_sq_bs(uint16_t out[8], const uint16_t a[8]) {
    uint16_t t0 = (uint16_t)(a[0] ^ a[4] ^ a[6]);
    uint16_t t1 = (uint16_t)(a[4] ^ a[6] ^ a[7]);
    uint16_t t2 = (uint16_t)(a[1] ^ a[5]);
    uint16_t t3 = (uint16_t)(a[4] ^ a[5] ^ a[6] ^ a[7]);
    uint16_t t4 = (uint16_t)(a[2] ^ a[4] ^ a[7]);
    uint16_t t5 = (uint16_t)(a[5] ^ a[6]);
    uint16_t t6 = (uint16_t)(a[3] ^ a[5]);
    uint16_t t7 = (uint16_t)(a[6] ^ a[7]);
    out[0] = t0; out[1] = t1; out[2] = t2; out[3] = t3;
    out[4] = t4; out[5] = t5; out[6] = t6; out[7] = t7;
}

static void aes_gf256_mul_bs(uint16_t out[8], const uint16_t a[8], const uint16_t b[8]) {
    uint16_t p[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint16_t cur[8];
    memcpy(cur, a, sizeof(cur));
    for (size_t i = 0; i < 8u; i++) {
        uint16_t bi = b[i];
        for (size_t j = 0; j < 8u; j++) {
            p[j] ^= (uint16_t)(cur[j] & bi);
        }
        uint16_t hi = cur[7];
        cur[7] = cur[6];
        cur[6] = cur[5];
        cur[5] = cur[4];
        cur[4] = (uint16_t)(cur[3] ^ hi);
        cur[3] = (uint16_t)(cur[2] ^ hi);
        cur[2] = cur[1];
        cur[1] = (uint16_t)(cur[0] ^ hi);
        cur[0] = hi;
    }
    memcpy(out, p, sizeof(p));
}

static void aes_sub_bytes_ct(uint8_t st[16]) {
    uint16_t x[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    for (size_t i = 0; i < 16u; i++) {
        uint8_t v = st[i];
        uint16_t bit = (uint16_t)(1u << i);
        for (size_t k = 0; k < 8u; k++) {
            x[k] |= (uint16_t)((0u - (uint16_t)((v >> k) & 1u)) & bit);
        }
    }

    /* Addition chain for x^254 (0^254 = 0, a^254 = a^-1 for all nonzero a in GF(2^8)) */
    uint16_t x2[8], x3[8], x6[8], x12[8], x15[8], x30[8], x60[8], x120[8], x240[8], x252[8], y[8];
    aes_gf256_sq_bs(x2, x);
    aes_gf256_mul_bs(x3, x2, x);
    aes_gf256_sq_bs(x6, x3);
    aes_gf256_sq_bs(x12, x6);
    aes_gf256_mul_bs(x15, x12, x3);
    aes_gf256_sq_bs(x30, x15);
    aes_gf256_sq_bs(x60, x30);
    aes_gf256_sq_bs(x120, x60);
    aes_gf256_sq_bs(x240, x120);
    aes_gf256_mul_bs(x252, x240, x12);
    aes_gf256_mul_bs(y, x252, x2);

    /* FIPS 197 affine transformation: s[k] = y[k] ^ y[k+4] ^ y[k+5] ^ y[k+6] ^ y[k+7] ^ c[k] */
    static const uint16_t AFF_C[8] = {
        0xFFFFu, 0xFFFFu, 0x0000u, 0x0000u, 0x0000u, 0xFFFFu, 0xFFFFu, 0x0000u
    };
    uint16_t s[8];
    for (size_t k = 0; k < 8u; k++) {
        s[k] = (uint16_t)(y[k] ^ y[(k + 4u) & 7u] ^ y[(k + 5u) & 7u] ^
                          y[(k + 6u) & 7u] ^ y[(k + 7u) & 7u] ^ AFF_C[k]);
    }

    for (size_t i = 0; i < 16u; i++) {
        uint8_t out_b = 0u;
        for (size_t k = 0; k < 8u; k++) {
            out_b |= (uint8_t)(((s[k] >> i) & 1u) << k);
        }
        st[i] = out_b;
    }
}

typedef struct {
    uint32_t rk[60]; /* 15 round keys (14 rounds + initial) for AES-256 */
} Aes256Ctx;

static uint32_t aes_sub_word(uint32_t w) {
    uint8_t blk[16];
    memset(blk, 0, sizeof(blk));
    blk[0] = (uint8_t)((w >> 24) & 0xFFu);
    blk[1] = (uint8_t)((w >> 16) & 0xFFu);
    blk[2] = (uint8_t)((w >>  8) & 0xFFu);
    blk[3] = (uint8_t)( w        & 0xFFu);
    aes_sub_bytes_ct(blk);
    uint32_t res = ((uint32_t)blk[0] << 24) |
                   ((uint32_t)blk[1] << 16) |
                   ((uint32_t)blk[2] <<  8) |
                    (uint32_t)blk[3];
    rosie_secure_zero(blk, sizeof(blk));
    return res;
}

static void aes256_init(Aes256Ctx *ctx, const uint8_t key[ROSIE_AES256_KEY_BYTES]) {
    static const uint8_t RCON[7] = { 0x01u, 0x02u, 0x04u, 0x08u, 0x10u, 0x20u, 0x40u };
    for (size_t i = 0; i < 8; i++) {
        ctx->rk[i] = load32_be(key + 4u * i);
    }
    for (size_t i = 8; i < 60; i++) {
        uint32_t temp = ctx->rk[i - 1u];
        if ((i & 7u) == 0u) {
            uint32_t rot = (temp << 8) | (temp >> 24);
            temp = aes_sub_word(rot) ^ ((uint32_t)RCON[(i >> 3) - 1u] << 24);
        } else if ((i & 7u) == 4u) {
            temp = aes_sub_word(temp);
        }
        ctx->rk[i] = ctx->rk[i - 8u] ^ temp;
    }
}

static uint8_t aes_xtime(uint8_t b) {
    return (uint8_t)((uint8_t)(b << 1) ^ (uint8_t)(0x1Bu & (uint8_t)(0u - (b >> 7))));
}

static void aes_add_round_key(uint8_t st[16], const uint32_t rk[4]) {
    for (size_t c = 0; c < 4; c++) {
        st[4u * c]      ^= (uint8_t)(rk[c] >> 24);
        st[4u * c + 1u] ^= (uint8_t)(rk[c] >> 16);
        st[4u * c + 2u] ^= (uint8_t)(rk[c] >>  8);
        st[4u * c + 3u] ^= (uint8_t)(rk[c]);
    }
}

static void aes256_encrypt_block(const Aes256Ctx *ctx, const uint8_t in[16], uint8_t out[16]) {
    uint8_t st[16];
    memcpy(st, in, 16u);
    aes_add_round_key(st, &ctx->rk[0]);

    for (size_t round = 1; round <= 14; round++) {
        /* Constant-time bitsliced SubBytes */
        aes_sub_bytes_ct(st);
        /* ShiftRows (column-major layout: st[4*col + row]) */
        uint8_t t;
        t = st[1];  st[1]  = st[5];  st[5]  = st[9];  st[9]  = st[13]; st[13] = t;
        t = st[2];  st[2]  = st[10]; st[10] = t;
        t = st[6];  st[6]  = st[14]; st[14] = t;
        t = st[15]; st[15] = st[11]; st[11] = st[7];  st[7]  = st[3];  st[3]  = t;

        /* MixColumns (all rounds except final round 14) */
        if (round < 14) {
            for (size_t c = 0; c < 4; c++) {
                size_t i = 4u * c;
                uint8_t a0 = st[i], a1 = st[i + 1u], a2 = st[i + 2u], a3 = st[i + 3u];
                uint8_t x = (uint8_t)(a0 ^ a1 ^ a2 ^ a3);
                st[i]      = (uint8_t)(a0 ^ x ^ aes_xtime((uint8_t)(a0 ^ a1)));
                st[i + 1u] = (uint8_t)(a1 ^ x ^ aes_xtime((uint8_t)(a1 ^ a2)));
                st[i + 2u] = (uint8_t)(a2 ^ x ^ aes_xtime((uint8_t)(a2 ^ a3)));
                st[i + 3u] = (uint8_t)(a3 ^ x ^ aes_xtime((uint8_t)(a3 ^ a0)));
            }
        }
        aes_add_round_key(st, &ctx->rk[4u * round]);
    }
    memcpy(out, st, 16u);
    rosie_secure_zero(st, sizeof(st));
}

/* Constant-time multiplication in GF(2^128) per NIST SP 800-38D Algorithm 1. */
static void ghash_mul(uint8_t x[16], const uint8_t h[16]) {
    uint64_t z_hi = 0, z_lo = 0;
    uint64_t v_hi = load64_be(h);
    uint64_t v_lo = load64_be(h + 8u);

    for (size_t i = 0; i < 128; i++) {
        uint64_t bit = ((uint64_t)x[i >> 3] >> (7u - (i & 7u))) & 1ULL;
        uint64_t mask = 0ULL - bit;
        z_hi ^= v_hi & mask;
        z_lo ^= v_lo & mask;

        uint64_t lsb = v_lo & 1ULL;
        uint64_t rmask = 0ULL - lsb;
        v_lo = (v_lo >> 1) | (v_hi << 63);
        v_hi = (v_hi >> 1) ^ (0xE100000000000000ULL & rmask);
    }
    store64_be(x, z_hi);
    store64_be(x + 8u, z_lo);
}

typedef struct {
    uint8_t h[16];
    uint8_t y[16];
    uint8_t buf[16];
    size_t buf_len;
} GhashCtx;

static void ghash_init(GhashCtx *g, const uint8_t h[16]) {
    memcpy(g->h, h, 16u);
    memset(g->y, 0, 16u);
    memset(g->buf, 0, 16u);
    g->buf_len = 0;
}

static void ghash_feed(GhashCtx *g, const uint8_t *data, size_t len) {
    if (!data || len == 0) {
        return;
    }
    size_t off = 0;
    if (g->buf_len > 0) {
        size_t take = 16u - g->buf_len;
        if (take > len) {
            take = len;
        }
        memcpy(g->buf + g->buf_len, data, take);
        g->buf_len += take;
        off += take;
        if (g->buf_len == 16u) {
            for (size_t i = 0; i < 16; i++) {
                g->y[i] ^= g->buf[i];
            }
            ghash_mul(g->y, g->h);
            g->buf_len = 0;
        }
    }
    while (off + 16u <= len) {
        for (size_t i = 0; i < 16; i++) {
            g->y[i] ^= data[off + i];
        }
        ghash_mul(g->y, g->h);
        off += 16u;
    }
    if (off < len) {
        g->buf_len = len - off;
        memcpy(g->buf, data + off, g->buf_len);
    }
}

static void ghash_pad_block(GhashCtx *g) {
    if (g->buf_len > 0) {
        for (size_t i = 0; i < g->buf_len; i++) {
            g->y[i] ^= g->buf[i];
        }
        ghash_mul(g->y, g->h);
        g->buf_len = 0;
    }
}

static void gcm_inc32(uint8_t ctr[16]) {
    uint32_t c = load32_be(ctr + 12u) + 1u;
    store32_be(ctr + 12u, c);
}

static void gcm_gctr(const Aes256Ctx *aes, const uint8_t icb[16],
                     const uint8_t *in, size_t len, uint8_t *out) {
    uint8_t ctr[16];
    uint8_t ks[16];
    memcpy(ctr, icb, 16u);
    size_t off = 0;
    while (off < len) {
        aes256_encrypt_block(aes, ctr, ks);
        gcm_inc32(ctr);
        size_t take = len - off;
        if (take > 16u) {
            take = 16u;
        }
        for (size_t i = 0; i < take; i++) {
            out[off + i] = (uint8_t)(in[off + i] ^ ks[i]);
        }
        off += take;
    }
    rosie_secure_zero(ctr, sizeof(ctr));
    rosie_secure_zero(ks, sizeof(ks));
}

/* Internal GCM helper supporting split AAD (aad1 || aad2) without heap copies. */
static bool aes256_gcm_encrypt_ex(const uint8_t key[ROSIE_AES256_KEY_BYTES],
                                  const uint8_t nonce[ROSIE_GCM_NONCE_BYTES],
                                  const uint8_t *aad1, size_t aad1_len,
                                  const uint8_t *aad2, size_t aad2_len,
                                  const uint8_t *pt, size_t pt_len,
                                  uint8_t *ct_out,
                                  uint8_t tag_out[ROSIE_GCM_TAG_BYTES]) {
    if (!key || !nonce || !tag_out || (pt_len > 0 && (!pt || !ct_out)) ||
        (aad1_len > 0 && !aad1) || (aad2_len > 0 && !aad2)) {
        return false;
    }
    /* SP 800-38D plaintext limit: 2^39 - 256 bits = 2^36 - 32 bytes. */
    if ((uint64_t)pt_len > ((1ULL << 36) - 32ULL)) {
        return false;
    }

    Aes256Ctx aes;
    aes256_init(&aes, key);

    uint8_t zero[16];
    uint8_t h[16];
    memset(zero, 0, sizeof(zero));
    aes256_encrypt_block(&aes, zero, h);

    uint8_t j0[16];
    memcpy(j0, nonce, ROSIE_GCM_NONCE_BYTES);
    store32_be(j0 + 12u, 1u);

    uint8_t icb[16];
    memcpy(icb, j0, 16u);
    gcm_inc32(icb);
    if (pt_len > 0) {
        gcm_gctr(&aes, icb, pt, pt_len, ct_out);
    }

    GhashCtx g;
    ghash_init(&g, h);
    ghash_feed(&g, aad1, aad1_len);
    ghash_feed(&g, aad2, aad2_len);
    ghash_pad_block(&g);
    ghash_feed(&g, ct_out, pt_len);
    ghash_pad_block(&g);

    uint8_t len_blk[16];
    store64_be(len_blk,      ((uint64_t)aad1_len + (uint64_t)aad2_len) * 8ULL);
    store64_be(len_blk + 8u, (uint64_t)pt_len * 8ULL);
    ghash_feed(&g, len_blk, 16u);

    uint8_t s0[16];
    aes256_encrypt_block(&aes, j0, s0);
    for (size_t i = 0; i < ROSIE_GCM_TAG_BYTES; i++) {
        tag_out[i] = (uint8_t)(g.y[i] ^ s0[i]);
    }

    rosie_secure_zero(&aes, sizeof(aes));
    rosie_secure_zero(&g, sizeof(g));
    rosie_secure_zero(h, sizeof(h));
    rosie_secure_zero(j0, sizeof(j0));
    rosie_secure_zero(icb, sizeof(icb));
    rosie_secure_zero(s0, sizeof(s0));
    return true;
}

static bool aes256_gcm_decrypt_ex(const uint8_t key[ROSIE_AES256_KEY_BYTES],
                                  const uint8_t nonce[ROSIE_GCM_NONCE_BYTES],
                                  const uint8_t *aad1, size_t aad1_len,
                                  const uint8_t *aad2, size_t aad2_len,
                                  const uint8_t *ct, size_t ct_len,
                                  const uint8_t tag[ROSIE_GCM_TAG_BYTES],
                                  uint8_t *pt_out) {
    if (!key || !nonce || !tag || (ct_len > 0 && (!ct || !pt_out)) ||
        (aad1_len > 0 && !aad1) || (aad2_len > 0 && !aad2)) {
        return false;
    }
    if ((uint64_t)ct_len > ((1ULL << 36) - 32ULL)) {
        return false;
    }

    Aes256Ctx aes;
    aes256_init(&aes, key);

    uint8_t zero[16];
    uint8_t h[16];
    memset(zero, 0, sizeof(zero));
    aes256_encrypt_block(&aes, zero, h);

    uint8_t j0[16];
    memcpy(j0, nonce, ROSIE_GCM_NONCE_BYTES);
    store32_be(j0 + 12u, 1u);

    /* Verify authentication tag BEFORE releasing any plaintext bytes. */
    GhashCtx g;
    ghash_init(&g, h);
    ghash_feed(&g, aad1, aad1_len);
    ghash_feed(&g, aad2, aad2_len);
    ghash_pad_block(&g);
    ghash_feed(&g, ct, ct_len);
    ghash_pad_block(&g);

    uint8_t len_blk[16];
    store64_be(len_blk,      ((uint64_t)aad1_len + (uint64_t)aad2_len) * 8ULL);
    store64_be(len_blk + 8u, (uint64_t)ct_len * 8ULL);
    ghash_feed(&g, len_blk, 16u);

    uint8_t s0[16];
    uint8_t expected_tag[ROSIE_GCM_TAG_BYTES];
    aes256_encrypt_block(&aes, j0, s0);
    for (size_t i = 0; i < ROSIE_GCM_TAG_BYTES; i++) {
        expected_tag[i] = (uint8_t)(g.y[i] ^ s0[i]);
    }

    bool tag_ok = rosie_ct_memeq(expected_tag, tag, ROSIE_GCM_TAG_BYTES);
    if (!tag_ok) {
        if (pt_out && ct_len > 0) {
            rosie_secure_zero(pt_out, ct_len);
        }
    } else if (ct_len > 0) {
        uint8_t icb[16];
        memcpy(icb, j0, 16u);
        gcm_inc32(icb);
        gcm_gctr(&aes, icb, ct, ct_len, pt_out);
        rosie_secure_zero(icb, sizeof(icb));
    }

    rosie_secure_zero(&aes, sizeof(aes));
    rosie_secure_zero(&g, sizeof(g));
    rosie_secure_zero(h, sizeof(h));
    rosie_secure_zero(j0, sizeof(j0));
    rosie_secure_zero(s0, sizeof(s0));
    rosie_secure_zero(expected_tag, sizeof(expected_tag));
    return tag_ok;
}

struct RosieAeadCtx {
#ifdef ROSIE_HAS_TLS
    mbedtls_gcm_context gcm;
#elif defined(_WIN32)
    BCRYPT_ALG_HANDLE   alg;
    BCRYPT_KEY_HANDLE   key;
    uint8_t            *key_obj;
    bool                hw_ok;
    uint8_t             raw_key[ROSIE_AES256_KEY_BYTES];
#else
    Aes256Ctx           aes;
    uint8_t             h[16];
#endif
};

RosieAeadCtx *rosie_aead_new(const uint8_t key[ROSIE_AES256_KEY_BYTES]) {
    if (!key) return NULL;
    RosieAeadCtx *c = (RosieAeadCtx *)calloc(1u, sizeof(*c));
    if (!c) return NULL;
#ifdef ROSIE_HAS_TLS
    mbedtls_gcm_init(&c->gcm);
    if (mbedtls_gcm_setkey(&c->gcm, MBEDTLS_CIPHER_ID_AES, key, 256u) != 0) {
        mbedtls_gcm_free(&c->gcm);
        free(c);
        return NULL;
    }
#elif defined(_WIN32)
    memcpy(c->raw_key, key, ROSIE_AES256_KEY_BYTES);
    if (BCryptOpenAlgorithmProvider(&c->alg, BCRYPT_AES_ALGORITHM, NULL, 0) == 0) {
        DWORD obj_len = 0, got = 0;
        if (BCryptSetProperty(c->alg, BCRYPT_CHAINING_MODE,
                              (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                              (ULONG)sizeof(BCRYPT_CHAIN_MODE_GCM), 0) == 0 &&
            BCryptGetProperty(c->alg, BCRYPT_OBJECT_LENGTH,
                              (PUCHAR)&obj_len, sizeof(obj_len), &got, 0) == 0 &&
            obj_len > 0) {
            c->key_obj = (uint8_t *)calloc(1u, obj_len);
            if (c->key_obj &&
                BCryptGenerateSymmetricKey(c->alg, &c->key, c->key_obj, obj_len,
                                           (PUCHAR)c->raw_key, ROSIE_AES256_KEY_BYTES, 0) == 0) {
                c->hw_ok = true;
            }
        }
        if (!c->hw_ok) {
            if (c->key) { BCryptDestroyKey(c->key); c->key = NULL; }
            if (c->key_obj) { free(c->key_obj); c->key_obj = NULL; }
            BCryptCloseAlgorithmProvider(c->alg, 0);
            c->alg = NULL;
        }
    }
#else
    aes256_init(&c->aes, key);
    uint8_t zero[16] = {0};
    aes256_encrypt_block(&c->aes, zero, c->h);
#endif
    return c;
}

void rosie_aead_free(RosieAeadCtx *c) {
    if (!c) return;
#ifdef ROSIE_HAS_TLS
    mbedtls_gcm_free(&c->gcm);
#elif defined(_WIN32)
    if (c->key) BCryptDestroyKey(c->key);
    if (c->alg) BCryptCloseAlgorithmProvider(c->alg, 0);
    if (c->key_obj) {
        free(c->key_obj);
        c->key_obj = NULL;
    }
    rosie_secure_zero(c->raw_key, sizeof(c->raw_key));
#else
    rosie_secure_zero(&c->aes, sizeof(c->aes));
    rosie_secure_zero(c->h, sizeof(c->h));
#endif
    free(c);
}

bool rosie_aead_encrypt(RosieAeadCtx *c,
                        const uint8_t nonce[ROSIE_GCM_NONCE_BYTES],
                        const uint8_t *aad, size_t aad_len,
                        const uint8_t *pt, size_t pt_len,
                        uint8_t *ct_out,
                        uint8_t tag_out[ROSIE_GCM_TAG_BYTES]) {
    if (!c || !nonce || !tag_out || (pt_len > 0u && (!pt || !ct_out)) || (aad_len > 0u && !aad)) {
        return false;
    }
#ifdef ROSIE_HAS_TLS
    static const uint8_t k_empty[1] = {0};
    uint8_t dummy_out[1] = {0};
    const uint8_t *in_p  = (pt_len > 0u)  ? pt     : k_empty;
    uint8_t       *out_p = (pt_len > 0u)  ? ct_out : dummy_out;
    const uint8_t *aad_p = (aad_len > 0u) ? aad    : k_empty;
    return mbedtls_gcm_crypt_and_tag(&c->gcm, MBEDTLS_GCM_ENCRYPT, pt_len,
                                     nonce, ROSIE_GCM_NONCE_BYTES,
                                     aad_p, aad_len, in_p, out_p,
                                     ROSIE_GCM_TAG_BYTES, tag_out) == 0;
#elif defined(_WIN32)
    if (c->hw_ok) {
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce    = (PUCHAR)nonce;
        info.cbNonce    = ROSIE_GCM_NONCE_BYTES;
        info.pbAuthData = (aad_len > 0u) ? (PUCHAR)aad : NULL;
        info.cbAuthData = (ULONG)aad_len;
        info.pbTag      = (PUCHAR)tag_out;
        info.cbTag      = ROSIE_GCM_TAG_BYTES;
        ULONG out_n = 0;
        uint8_t dummy[1] = {0};
        NTSTATUS st = BCryptEncrypt(c->key,
                                    (pt_len > 0u) ? (PUCHAR)pt : dummy, (ULONG)pt_len,
                                    &info, NULL, 0,
                                    (pt_len > 0u) ? (PUCHAR)ct_out : dummy, (ULONG)pt_len,
                                    &out_n, 0);
        return st == 0 && out_n == (ULONG)pt_len;
    }
    return aes256_gcm_encrypt_ex(c->raw_key, nonce, aad, aad_len, NULL, 0u, pt, pt_len, ct_out, tag_out);
#else
    uint8_t j0[16];
    memcpy(j0, nonce, ROSIE_GCM_NONCE_BYTES);
    store32_be(j0 + 12u, 1u);
    if (pt_len > 0u) {
        uint8_t icb[16];
        memcpy(icb, j0, 16u);
        gcm_inc32(icb);
        gcm_gctr(&c->aes, icb, pt, pt_len, ct_out);
        rosie_secure_zero(icb, sizeof(icb));
    }
    GhashCtx g;
    ghash_init(&g, c->h);
    ghash_feed(&g, aad, aad_len);
    ghash_pad_block(&g);
    ghash_feed(&g, ct_out, pt_len);
    ghash_pad_block(&g);
    uint8_t len_blk[16];
    store64_be(len_blk,      (uint64_t)aad_len * 8ULL);
    store64_be(len_blk + 8u, (uint64_t)pt_len * 8ULL);
    ghash_feed(&g, len_blk, 16u);
    uint8_t s0[16];
    aes256_encrypt_block(&c->aes, j0, s0);
    for (size_t i = 0; i < ROSIE_GCM_TAG_BYTES; i++) tag_out[i] = (uint8_t)(g.y[i] ^ s0[i]);
    rosie_secure_zero(&g, sizeof(g));
    rosie_secure_zero(j0, sizeof(j0));
    rosie_secure_zero(s0, sizeof(s0));
    return true;
#endif
}

bool rosie_aead_decrypt(RosieAeadCtx *c,
                        const uint8_t nonce[ROSIE_GCM_NONCE_BYTES],
                        const uint8_t *aad, size_t aad_len,
                        const uint8_t *ct, size_t ct_len,
                        const uint8_t tag[ROSIE_GCM_TAG_BYTES],
                        uint8_t *pt_out) {
    if (!c || !nonce || !tag || (ct_len > 0u && (!ct || !pt_out)) || (aad_len > 0u && !aad)) {
        return false;
    }
#ifdef ROSIE_HAS_TLS
    static const uint8_t k_empty[1] = {0};
    uint8_t dummy_out[1] = {0};
    const uint8_t *in_p  = (ct_len > 0u)  ? ct     : k_empty;
    uint8_t       *out_p = (ct_len > 0u)  ? pt_out : dummy_out;
    const uint8_t *aad_p = (aad_len > 0u) ? aad    : k_empty;
    int rc = mbedtls_gcm_auth_decrypt(&c->gcm, ct_len, nonce, ROSIE_GCM_NONCE_BYTES,
                                      aad_p, aad_len, tag, ROSIE_GCM_TAG_BYTES, in_p, out_p);
    if (rc != 0) {
        if (pt_out && ct_len > 0u) rosie_secure_zero(pt_out, ct_len);
        return false;
    }
    return true;
#elif defined(_WIN32)
    if (c->hw_ok) {
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce    = (PUCHAR)nonce;
        info.cbNonce    = ROSIE_GCM_NONCE_BYTES;
        info.pbAuthData = (aad_len > 0u) ? (PUCHAR)aad : NULL;
        info.cbAuthData = (ULONG)aad_len;
        info.pbTag      = (PUCHAR)tag;
        info.cbTag      = ROSIE_GCM_TAG_BYTES;
        ULONG out_n = 0;
        uint8_t dummy[1] = {0};
        NTSTATUS st = BCryptDecrypt(c->key,
                                    (ct_len > 0u) ? (PUCHAR)ct : dummy, (ULONG)ct_len,
                                    &info, NULL, 0,
                                    (ct_len > 0u) ? (PUCHAR)pt_out : dummy, (ULONG)ct_len,
                                    &out_n, 0);
        if (st != 0 || out_n != (ULONG)ct_len) {
            if (pt_out && ct_len > 0u) rosie_secure_zero(pt_out, ct_len);
            return false;
        }
        return true;
    }
    return aes256_gcm_decrypt_ex(c->raw_key, nonce, aad, aad_len, NULL, 0u, ct, ct_len, tag, pt_out);
#else
    uint8_t j0[16];
    memcpy(j0, nonce, ROSIE_GCM_NONCE_BYTES);
    store32_be(j0 + 12u, 1u);
    GhashCtx g;
    ghash_init(&g, c->h);
    ghash_feed(&g, aad, aad_len);
    ghash_pad_block(&g);
    ghash_feed(&g, ct, ct_len);
    ghash_pad_block(&g);
    uint8_t len_blk[16];
    store64_be(len_blk,      (uint64_t)aad_len * 8ULL);
    store64_be(len_blk + 8u, (uint64_t)ct_len * 8ULL);
    ghash_feed(&g, len_blk, 16u);
    uint8_t s0[16], exp_tag[ROSIE_GCM_TAG_BYTES];
    aes256_encrypt_block(&c->aes, j0, s0);
    for (size_t i = 0; i < ROSIE_GCM_TAG_BYTES; i++) exp_tag[i] = (uint8_t)(g.y[i] ^ s0[i]);
    bool ok = rosie_ct_memeq(exp_tag, tag, ROSIE_GCM_TAG_BYTES);
    if (!ok) {
        if (pt_out && ct_len > 0u) rosie_secure_zero(pt_out, ct_len);
    } else if (ct_len > 0u) {
        uint8_t icb[16];
        memcpy(icb, j0, 16u);
        gcm_inc32(icb);
        gcm_gctr(&c->aes, icb, ct, ct_len, pt_out);
        rosie_secure_zero(icb, sizeof(icb));
    }
    rosie_secure_zero(&g, sizeof(g));
    rosie_secure_zero(j0, sizeof(j0));
    rosie_secure_zero(s0, sizeof(s0));
    rosie_secure_zero(exp_tag, sizeof(exp_tag));
    return ok;
#endif
}

bool rosie_aes256_gcm_encrypt(const uint8_t key[ROSIE_AES256_KEY_BYTES],
                              const uint8_t nonce[ROSIE_GCM_NONCE_BYTES],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *pt, size_t pt_len,
                              uint8_t *ct_out,
                              uint8_t tag_out[ROSIE_GCM_TAG_BYTES]) {
#ifdef ROSIE_HAS_TLS
    if (!key || !nonce || !tag_out || (pt_len > 0u && (!pt || !ct_out)) || (aad_len > 0u && !aad)) {
        return false;
    }
    static const uint8_t k_empty[1] = {0};
    uint8_t dummy_out[1] = {0};
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    bool ok = (mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256u) == 0 &&
               mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, pt_len,
                                         nonce, ROSIE_GCM_NONCE_BYTES,
                                         (aad_len > 0u) ? aad : k_empty, aad_len,
                                         (pt_len > 0u) ? pt : k_empty,
                                         (pt_len > 0u) ? ct_out : dummy_out,
                                         ROSIE_GCM_TAG_BYTES, tag_out) == 0);
    mbedtls_gcm_free(&gcm);
    return ok;
#else
    return aes256_gcm_encrypt_ex(key, nonce, aad, aad_len, NULL, 0,
                                 pt, pt_len, ct_out, tag_out);
#endif
}

bool rosie_aes256_gcm_decrypt(const uint8_t key[ROSIE_AES256_KEY_BYTES],
                              const uint8_t nonce[ROSIE_GCM_NONCE_BYTES],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *ct, size_t ct_len,
                              const uint8_t tag[ROSIE_GCM_TAG_BYTES],
                              uint8_t *pt_out) {
#ifdef ROSIE_HAS_TLS
    if (!key || !nonce || !tag || (ct_len > 0u && (!ct || !pt_out)) || (aad_len > 0u && !aad)) {
        return false;
    }
    static const uint8_t k_empty[1] = {0};
    uint8_t dummy_out[1] = {0};
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = -1;
    if (mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256u) == 0) {
        rc = mbedtls_gcm_auth_decrypt(&gcm, ct_len, nonce, ROSIE_GCM_NONCE_BYTES,
                                      (aad_len > 0u) ? aad : k_empty, aad_len,
                                      tag, ROSIE_GCM_TAG_BYTES,
                                      (ct_len > 0u) ? ct : k_empty,
                                      (ct_len > 0u) ? pt_out : dummy_out);
    }
    mbedtls_gcm_free(&gcm);
    if (rc != 0) {
        if (pt_out && ct_len > 0u) rosie_secure_zero(pt_out, ct_len);
        return false;
    }
    return true;
#else
    return aes256_gcm_decrypt_ex(key, nonce, aad, aad_len, NULL, 0,
                                 ct, ct_len, tag, pt_out);
#endif
}

bool rosie_pqc_seal_envelope(const uint8_t key[ROSIE_AES256_KEY_BYTES],
                             const uint8_t *aad, size_t aad_len,
                             const uint8_t *pt, size_t pt_len,
                             uint8_t **out_buf, size_t *out_len) {
    if (!key || !out_buf || !out_len || (pt_len > 0 && !pt) || (aad_len > 0 && !aad)) {
        return false;
    }
    *out_buf = NULL;
    *out_len = 0;

    if (pt_len > SIZE_MAX - ROSIE_ENV_OVERHEAD_BYTES) {
        return false;
    }
    size_t total = ROSIE_ENV_OVERHEAD_BYTES + pt_len;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) {
        return false;
    }

    /* Header (20 B): "RSE1" + 4-byte LE flags (0) + 12-byte random nonce. */
    buf[0] = 'R'; buf[1] = 'S'; buf[2] = 'E'; buf[3] = '1';
    store32_le(buf + 4u, 0u);
    if (!rosie_csprng(buf + 8u, ROSIE_GCM_NONCE_BYTES)) {
        rosie_secure_zero(buf, total);
        free(buf);
        return false;
    }

    /* Bind both the 20-byte header and caller AAD into GCM authentication. */
    if (!aes256_gcm_encrypt_ex(key, buf + 8u,
                               buf, ROSIE_ENV_HDR_BYTES,
                               aad, aad_len,
                               pt, pt_len,
                               buf + ROSIE_ENV_HDR_BYTES,
                               buf + ROSIE_ENV_HDR_BYTES + pt_len)) {
        rosie_secure_zero(buf, total);
        free(buf);
        return false;
    }

    *out_buf = buf;
    *out_len = total;
    return true;
}

bool rosie_pqc_open_envelope(const uint8_t key[ROSIE_AES256_KEY_BYTES],
                             const uint8_t *aad, size_t aad_len,
                             const uint8_t *env, size_t env_len,
                             uint8_t **out_pt, size_t *out_pt_len) {
    if (!key || !env || !out_pt || !out_pt_len || (aad_len > 0 && !aad)) {
        return false;
    }
    *out_pt = NULL;
    *out_pt_len = 0;

    if (env_len < ROSIE_ENV_OVERHEAD_BYTES) {
        return false;
    }
    if (env[0] != 'R' || env[1] != 'S' || env[2] != 'E' || env[3] != '1') {
        return false;
    }
    if (load32_le(env + 4u) != 0u) {
        return false;
    }

    size_t pt_len = env_len - ROSIE_ENV_OVERHEAD_BYTES;
    uint8_t *pt_buf = (uint8_t *)malloc(pt_len > 0 ? pt_len : 1u);
    if (!pt_buf) {
        return false;
    }

    if (!aes256_gcm_decrypt_ex(key, env + 8u,
                               env, ROSIE_ENV_HDR_BYTES,
                               aad, aad_len,
                               env + ROSIE_ENV_HDR_BYTES, pt_len,
                               env + ROSIE_ENV_HDR_BYTES + pt_len,
                               pt_buf)) {
        rosie_secure_zero(pt_buf, pt_len);
        free(pt_buf);
        return false;
    }

    *out_pt = pt_buf;
    *out_pt_len = pt_len;
    return true;
}

/* ========================================================================= *
 *  8. RFC 7693 BLAKE2b & RFC 9106 Argon2id Memory-Hard KDF                  *
 * ========================================================================= */

static const uint64_t BLAKE2B_IV[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL,
    0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
    0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
};

static const uint8_t BLAKE2B_SIGMA[10][16] = {
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15 },
    { 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3 },
    { 11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4 },
    {  7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8 },
    {  9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13 },
    {  2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9 },
    { 12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11 },
    { 13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10 },
    {  6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5 },
    { 10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0 }
};

typedef struct {
    uint64_t h[8];
    uint64_t t[2];
    uint8_t buf[128];
    size_t buf_len;
    size_t out_len;
} Blake2bCtx;

#define BLAKE2B_G(v, a, b, c, d, x, y)            \
    do {                                          \
        (v)[a] = (v)[a] + (v)[b] + (x);           \
        (v)[d] = rotr64((v)[d] ^ (v)[a], 32);     \
        (v)[c] = (v)[c] + (v)[d];                 \
        (v)[b] = rotr64((v)[b] ^ (v)[c], 24);     \
        (v)[a] = (v)[a] + (v)[b] + (y);           \
        (v)[d] = rotr64((v)[d] ^ (v)[a], 16);     \
        (v)[c] = (v)[c] + (v)[d];                 \
        (v)[b] = rotr64((v)[b] ^ (v)[c], 63);     \
    } while (0)

static void blake2b_compress(Blake2bCtx *ctx, const uint8_t block[128], bool last) {
    uint64_t m[16];
    uint64_t v[16];
    for (size_t i = 0; i < 16; i++) {
        m[i] = load64_le(block + 8u * i);
    }
    for (size_t i = 0; i < 8; i++) {
        v[i]      = ctx->h[i];
        v[i + 8u] = BLAKE2B_IV[i];
    }
    v[12] ^= ctx->t[0];
    v[13] ^= ctx->t[1];
    if (last) {
        v[14] = ~v[14];
    }

    for (size_t r = 0; r < 12; r++) {
        const uint8_t *s = BLAKE2B_SIGMA[r % 10u];
        BLAKE2B_G(v, 0, 4,  8, 12, m[s[ 0]], m[s[ 1]]);
        BLAKE2B_G(v, 1, 5,  9, 13, m[s[ 2]], m[s[ 3]]);
        BLAKE2B_G(v, 2, 6, 10, 14, m[s[ 4]], m[s[ 5]]);
        BLAKE2B_G(v, 3, 7, 11, 15, m[s[ 6]], m[s[ 7]]);
        BLAKE2B_G(v, 0, 5, 10, 15, m[s[ 8]], m[s[ 9]]);
        BLAKE2B_G(v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
        BLAKE2B_G(v, 2, 7,  8, 13, m[s[12]], m[s[13]]);
        BLAKE2B_G(v, 3, 4,  9, 14, m[s[14]], m[s[15]]);
    }

    for (size_t i = 0; i < 8; i++) {
        ctx->h[i] ^= v[i] ^ v[i + 8u];
    }
    rosie_secure_zero(m, sizeof(m));
    rosie_secure_zero(v, sizeof(v));
}

#undef BLAKE2B_G

static void blake2b_inc_counter(Blake2bCtx *ctx, uint64_t inc) {
    ctx->t[0] += inc;
    if (ctx->t[0] < inc) {
        ctx->t[1]++;
    }
}

static bool blake2b_init(Blake2bCtx *ctx, const uint8_t *key, size_t key_len, size_t out_len) {
    if (out_len < 1u || out_len > 64u || key_len > 64u || (key_len > 0 && !key)) {
        return false;
    }
    memcpy(ctx->h, BLAKE2B_IV, sizeof(ctx->h));
    ctx->h[0] ^= 0x01010000ULL ^ ((uint64_t)key_len << 8) ^ (uint64_t)out_len;
    ctx->t[0] = 0;
    ctx->t[1] = 0;
    ctx->buf_len = 0;
    ctx->out_len = out_len;
    memset(ctx->buf, 0, sizeof(ctx->buf));

    if (key_len > 0) {
        memcpy(ctx->buf, key, key_len);
        ctx->buf_len = 128u;
    }
    return true;
}

static void blake2b_update(Blake2bCtx *ctx, const uint8_t *in, size_t len) {
    if (!in || len == 0) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        /* Compress only when strictly more data arrives so the final block is deferred. */
        if (ctx->buf_len == 128u) {
            blake2b_inc_counter(ctx, 128ULL);
            blake2b_compress(ctx, ctx->buf, false);
            ctx->buf_len = 0;
        }
        ctx->buf[ctx->buf_len++] = in[i];
    }
}

static void blake2b_final(Blake2bCtx *ctx, uint8_t *out) {
    blake2b_inc_counter(ctx, (uint64_t)ctx->buf_len);
    if (ctx->buf_len < 128u) {
        memset(ctx->buf + ctx->buf_len, 0, 128u - ctx->buf_len);
    }
    blake2b_compress(ctx, ctx->buf, true);

    uint8_t digest[64];
    for (size_t i = 0; i < 8; i++) {
        store64_le(digest + 8u * i, ctx->h[i]);
    }
    memcpy(out, digest, ctx->out_len);
    rosie_secure_zero(digest, sizeof(digest));
    rosie_secure_zero(ctx, sizeof(*ctx));
}

void rosie_blake2b(const uint8_t *in, size_t in_len,
                   const uint8_t *key, size_t key_len,
                   uint8_t *out, size_t out_len) {
    if (!out || out_len < 1u || out_len > 64u) {
        return;
    }
    Blake2bCtx ctx;
    if (!blake2b_init(&ctx, key, key_len, out_len)) {
        return;
    }
    blake2b_update(&ctx, in, in_len);
    blake2b_final(&ctx, out);
}

/* ---------- RFC 9106 Argon2id (type = 2, version = 0x13) ---------- */

typedef struct {
    uint64_t v[128]; /* 1024-byte Argon2 memory block */
} Argon2Block;

/* RFC 9106 Section 3.3 variable-length hash H'(in, out_len). */
static void argon2_h_prime(const uint8_t *in, size_t in_len, uint8_t *out, uint32_t out_len) {
    uint8_t le_len[4];
    store32_le(le_len, out_len);

    if (out_len <= 64u) {
        Blake2bCtx ctx = {0};
        (void)blake2b_init(&ctx, NULL, 0, out_len);
        blake2b_update(&ctx, le_len, 4u);
        blake2b_update(&ctx, in, in_len);
        blake2b_final(&ctx, out);
        return;
    }

    uint32_t r = ((out_len + 31u) / 32u) - 2u;
    uint8_t v[64];
    Blake2bCtx ctx = {0};
    (void)blake2b_init(&ctx, NULL, 0, 64u);
    blake2b_update(&ctx, le_len, 4u);
    blake2b_update(&ctx, in, in_len);
    blake2b_final(&ctx, v);
    memcpy(out, v, 32u);

    for (uint32_t i = 1; i < r; i++) {
        rosie_blake2b(v, 64u, NULL, 0, v, 64u);
        memcpy(out + 32u * (size_t)i, v, 32u);
    }

    uint32_t rem = out_len - 32u * r;
    rosie_blake2b(v, 64u, NULL, 0, out + 32u * (size_t)r, rem);
    rosie_secure_zero(v, sizeof(v));
}

/* RFC 9106 Section 3.6 Argon2 GB round with 32x32->64-bit multiplication. */
#define ARGON2_GB(a, b, c, d)                                                    \
    do {                                                                         \
        (a) = (a) + (b) + 2ULL * ((uint64_t)(uint32_t)(a)) * ((uint64_t)(uint32_t)(b)); \
        (d) = rotr64((d) ^ (a), 32);                                             \
        (c) = (c) + (d) + 2ULL * ((uint64_t)(uint32_t)(c)) * ((uint64_t)(uint32_t)(d)); \
        (b) = rotr64((b) ^ (c), 24);                                             \
        (a) = (a) + (b) + 2ULL * ((uint64_t)(uint32_t)(a)) * ((uint64_t)(uint32_t)(b)); \
        (d) = rotr64((d) ^ (a), 16);                                             \
        (c) = (c) + (d) + 2ULL * ((uint64_t)(uint32_t)(c)) * ((uint64_t)(uint32_t)(d)); \
        (b) = rotr64((b) ^ (c), 63);                                             \
    } while (0)

#define ARGON2_P(v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13, v14, v15) \
    do {                                                                               \
        ARGON2_GB(v0, v4,  v8, v12);                                                   \
        ARGON2_GB(v1, v5,  v9, v13);                                                   \
        ARGON2_GB(v2, v6, v10, v14);                                                   \
        ARGON2_GB(v3, v7, v11, v15);                                                   \
        ARGON2_GB(v0, v5, v10, v15);                                                   \
        ARGON2_GB(v1, v6, v11, v12);                                                   \
        ARGON2_GB(v2, v7,  v8, v13);                                                   \
        ARGON2_GB(v3, v4,  v9, v14);                                                   \
    } while (0)

/* RFC 9106 Section 3.5 compression function G(X, Y); XORs into `out` if `with_xor`. */
static void argon2_fill_block(Argon2Block *out, const Argon2Block *prev,
                              const Argon2Block *ref, bool with_xor) {
    Argon2Block r, z;
    for (size_t i = 0; i < 128; i++) {
        r.v[i] = prev->v[i] ^ ref->v[i];
        z.v[i] = r.v[i];
    }

    /* Row-wise permutation P on 8 rows of 16 uint64_t words. */
    for (size_t i = 0; i < 8; i++) {
        size_t b = 16u * i;
        ARGON2_P(z.v[b +  0], z.v[b +  1], z.v[b +  2], z.v[b +  3],
                 z.v[b +  4], z.v[b +  5], z.v[b +  6], z.v[b +  7],
                 z.v[b +  8], z.v[b +  9], z.v[b + 10], z.v[b + 11],
                 z.v[b + 12], z.v[b + 13], z.v[b + 14], z.v[b + 15]);
    }
    /* Column-wise permutation P on 8 column pairs of 16 uint64_t words. */
    for (size_t i = 0; i < 8; i++) {
        size_t b = 2u * i;
        ARGON2_P(z.v[b +   0], z.v[b +   1], z.v[b +  16], z.v[b +  17],
                 z.v[b +  32], z.v[b +  33], z.v[b +  48], z.v[b +  49],
                 z.v[b +  64], z.v[b +  65], z.v[b +  80], z.v[b +  81],
                 z.v[b +  96], z.v[b +  97], z.v[b + 112], z.v[b + 113]);
    }

    if (with_xor) {
        for (size_t i = 0; i < 128; i++) {
            out->v[i] ^= r.v[i] ^ z.v[i];
        }
    } else {
        for (size_t i = 0; i < 128; i++) {
            out->v[i] = r.v[i] ^ z.v[i];
        }
    }
    rosie_secure_zero(&r, sizeof(r));
    rosie_secure_zero(&z, sizeof(z));
}

#undef ARGON2_P
#undef ARGON2_GB

static void argon2_next_addresses(Argon2Block *addr, Argon2Block *input, const Argon2Block *zero) {
    input->v[6]++;
    argon2_fill_block(addr, zero, input, false);
    argon2_fill_block(addr, zero, addr, false);
}

static uint32_t argon2_index_alpha(uint32_t pass, uint32_t slice, uint32_t index,
                                   uint32_t lane_length, uint32_t seg_length,
                                   uint32_t j1, bool same_lane) {
    uint32_t ref_area_size;
    if (pass == 0) {
        if (slice == 0) {
            ref_area_size = index - 1u;
        } else if (same_lane) {
            ref_area_size = slice * seg_length + index - 1u;
        } else {
            ref_area_size = slice * seg_length - (index == 0 ? 1u : 0u);
        }
    } else {
        if (same_lane) {
            ref_area_size = lane_length - seg_length + index - 1u;
        } else {
            ref_area_size = lane_length - seg_length - (index == 0 ? 1u : 0u);
        }
    }

    uint64_t rel_pos = ((uint64_t)j1 * (uint64_t)j1) >> 32;
    rel_pos = (uint64_t)ref_area_size - 1ULL - (((uint64_t)ref_area_size * rel_pos) >> 32);

    uint32_t start_pos = 0;
    if (pass != 0) {
        start_pos = (slice == 3u) ? 0u : (slice + 1u) * seg_length;
    }
    return (uint32_t)(((uint64_t)start_pos + rel_pos) % (uint64_t)lane_length);
}

bool rosie_argon2id_derive(const uint8_t *password, size_t password_len,
                           const uint8_t *salt, size_t salt_len,
                           uint32_t t_cost, uint32_t m_cost_kib, uint32_t lanes,
                           uint8_t *out_key, size_t out_len) {
    if (!out_key || out_len < 4u || out_len > 0xFFFFFFFFu ||
        t_cost < 1u || lanes < 1u || lanes > 0x00FFFFFFu ||
        (password_len > 0 && !password) || (salt_len > 0 && !salt) ||
        password_len > 0xFFFFFFFFu || salt_len > 0xFFFFFFFFu) {
        return false;
    }
    if ((uint64_t)m_cost_kib < 8ULL * (uint64_t)lanes) {
        return false;
    }

    uint32_t seg_length  = m_cost_kib / (4u * lanes);
    uint32_t lane_length = 4u * seg_length;
    uint64_t mem_blocks64 = (uint64_t)lane_length * (uint64_t)lanes;
    if (mem_blocks64 == 0 || mem_blocks64 > SIZE_MAX / sizeof(Argon2Block)) {
        return false;
    }
    size_t mem_blocks = (size_t)mem_blocks64;

    Argon2Block *mem = (Argon2Block *)calloc(mem_blocks, sizeof(Argon2Block));
    if (!mem) {
        return false;
    }

    /* Step 1: Compute initial 64-byte hash H0 (RFC 9106 Section 3.2). */
    uint8_t h0[64];
    uint8_t le[4];
    Blake2bCtx bctx;
    (void)blake2b_init(&bctx, NULL, 0, 64u);
    store32_le(le, lanes);                  blake2b_update(&bctx, le, 4u);
    store32_le(le, (uint32_t)out_len);      blake2b_update(&bctx, le, 4u);
    store32_le(le, m_cost_kib);             blake2b_update(&bctx, le, 4u);
    store32_le(le, t_cost);                 blake2b_update(&bctx, le, 4u);
    store32_le(le, 0x13u);                  blake2b_update(&bctx, le, 4u); /* version 1.3 */
    store32_le(le, 2u);                     blake2b_update(&bctx, le, 4u); /* Argon2id */
    store32_le(le, (uint32_t)password_len); blake2b_update(&bctx, le, 4u);
    if (password_len > 0) {
        blake2b_update(&bctx, password, password_len);
    }
    store32_le(le, (uint32_t)salt_len);     blake2b_update(&bctx, le, 4u);
    if (salt_len > 0) {
        blake2b_update(&bctx, salt, salt_len);
    }
    store32_le(le, 0u); blake2b_update(&bctx, le, 4u); /* secret length = 0 */
    store32_le(le, 0u); blake2b_update(&bctx, le, 4u); /* ad length = 0 */
    blake2b_final(&bctx, h0);

    /* Step 2: Initialize first two blocks of each lane via H'. */
    uint8_t block_seed[72];
    uint8_t block_bytes[1024];
    memcpy(block_seed, h0, 64u);
    for (uint32_t lane = 0; lane < lanes; lane++) {
        store32_le(block_seed + 68u, lane);
        for (uint32_t idx = 0; idx < 2u; idx++) {
            store32_le(block_seed + 64u, idx);
            argon2_h_prime(block_seed, sizeof(block_seed), block_bytes, 1024u);
            Argon2Block *dst = &mem[(size_t)lane * (size_t)lane_length + (size_t)idx];
            for (size_t w = 0; w < 128; w++) {
                dst->v[w] = load64_le(block_bytes + 8u * w);
            }
        }
    }

    /* Step 3: Fill memory matrix across passes, slices, and lanes. */
    Argon2Block zero_blk, input_blk, addr_blk;
    memset(&zero_blk, 0, sizeof(zero_blk));

    for (uint32_t pass = 0; pass < t_cost; pass++) {
        for (uint32_t slice = 0; slice < 4u; slice++) {
            bool data_indep = (pass == 0u) && (slice < 2u);
            uint32_t start_idx = (pass == 0u && slice == 0u) ? 2u : 0u;

            for (uint32_t lane = 0; lane < lanes; lane++) {
                if (data_indep) {
                    memset(&input_blk, 0, sizeof(input_blk));
                    input_blk.v[0] = (uint64_t)pass;
                    input_blk.v[1] = (uint64_t)lane;
                    input_blk.v[2] = (uint64_t)slice;
                    input_blk.v[3] = (uint64_t)mem_blocks;
                    input_blk.v[4] = (uint64_t)t_cost;
                    input_blk.v[5] = 2ULL; /* Argon2id */
                    if (pass == 0u && slice == 0u) {
                        /* Pre-generate counter=1 address block since loop begins at index 2. */
                        argon2_next_addresses(&addr_blk, &input_blk, &zero_blk);
                    }
                }

                uint32_t curr_off = slice * seg_length + start_idx;
                uint32_t prev_off = (curr_off == 0u) ? (lane_length - 1u) : (curr_off - 1u);

                for (uint32_t idx = start_idx; idx < seg_length; idx++) {
                    uint64_t pseudo_rand;
                    if (data_indep) {
                        if ((idx & 127u) == 0u) {
                            argon2_next_addresses(&addr_blk, &input_blk, &zero_blk);
                        }
                        pseudo_rand = addr_blk.v[idx & 127u];
                    } else {
                        pseudo_rand = mem[(size_t)lane * (size_t)lane_length + (size_t)prev_off].v[0];
                    }

                    uint32_t j1 = (uint32_t)(pseudo_rand & 0xFFFFFFFFULL);
                    uint32_t j2 = (uint32_t)(pseudo_rand >> 32);
                    uint32_t ref_lane = (pass == 0u && slice == 0u) ? lane : (j2 % lanes);
                    uint32_t ref_idx  = argon2_index_alpha(pass, slice, idx, lane_length,
                                                           seg_length, j1, ref_lane == lane);

                    Argon2Block *curr_blk = &mem[(size_t)lane * (size_t)lane_length + (size_t)curr_off];
                    const Argon2Block *prev_blk = &mem[(size_t)lane * (size_t)lane_length + (size_t)prev_off];
                    const Argon2Block *ref_blk  = &mem[(size_t)ref_lane * (size_t)lane_length + (size_t)ref_idx];

                    argon2_fill_block(curr_blk, prev_blk, ref_blk, pass > 0u);

                    prev_off = curr_off;
                    curr_off++;
                }
            }
        }
    }

    /* Step 4: Final block C = XOR of last block of every lane -> H'(C, out_len). */
    Argon2Block final_blk = mem[(size_t)(lane_length - 1u)];
    for (uint32_t lane = 1; lane < lanes; lane++) {
        const Argon2Block *last = &mem[(size_t)lane * (size_t)lane_length + (size_t)(lane_length - 1u)];
        for (size_t w = 0; w < 128; w++) {
            final_blk.v[w] ^= last->v[w];
        }
    }
    for (size_t w = 0; w < 128; w++) {
        store64_le(block_bytes + 8u * w, final_blk.v[w]);
    }
    argon2_h_prime(block_bytes, sizeof(block_bytes), out_key, (uint32_t)out_len);

    /* Wipe all sensitive memory before freeing. */
    rosie_secure_zero(mem, mem_blocks * sizeof(Argon2Block));
    free(mem);
    rosie_secure_zero(h0, sizeof(h0));
    rosie_secure_zero(block_seed, sizeof(block_seed));
    rosie_secure_zero(block_bytes, sizeof(block_bytes));
    rosie_secure_zero(&input_blk, sizeof(input_blk));
    rosie_secure_zero(&addr_blk, sizeof(addr_blk));
    rosie_secure_zero(&final_blk, sizeof(final_blk));
    return true;
}
