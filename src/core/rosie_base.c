/* Rosie Pure C17 Core Foundation implementation (Linux / Windows / macOS). */
#include "rosie_base.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <direct.h>
  #include <fcntl.h>
  #include <io.h>
  #include <sys/stat.h>
  #include <windows.h>
  #define ROSIE_PATH_SEP '\\'
#else
  #include <fcntl.h>
  #include <pthread.h>
  #include <sys/stat.h>
  #include <time.h>
  #include <unistd.h>
  #if defined(__GLIBC__)
    #include <malloc.h>
  #endif
  #define ROSIE_PATH_SEP '/'
#endif

void rosie_mem_configure_arenas(void) {
#if defined(__GLIBC__) && !defined(_WIN32)
    /* Cap glibc per-thread 64 MiB malloc arenas to prevent multi-thread RSS bloat. */
    (void)mallopt(M_ARENA_MAX, 2);
#endif
}

void rosie_mem_trim(void) {
#if defined(__GLIBC__) && !defined(_WIN32)
    (void)malloc_trim(0);
#endif
}

/* ---------- RosieStr ---------- */

static bool str_reserve(RosieStr *s, size_t extra) {
    size_t need = s->len + extra + 1;
    if (need <= s->cap && s->data) return true;
    size_t new_cap = (s->cap > 0) ? s->cap : 64;
    while (new_cap < need) new_cap *= 2;
    char *buf = (char *)realloc(s->data, new_cap);
    if (!buf) return false;
    if (!s->data) buf[0] = '\0';
    s->data = buf;
    s->cap  = new_cap;
    return true;
}

void rosie_str_init(RosieStr *s, size_t initial_cap) {
    if (!s) return;
    s->data = NULL;
    s->len  = 0;
    s->cap  = 0;
    str_reserve(s, initial_cap > 0 ? initial_cap : 32);
}

void rosie_str_clear(RosieStr *s) {
    if (!s) return;
    free(s->data);
    s->data = NULL;
    s->len  = 0;
    s->cap  = 0;
}

char *rosie_str_take(RosieStr *s) {
    if (!s) return NULL;
    if (!s->data) {
        char *empty = rosie_strdup("");
        return empty;
    }
    char *out = s->data;
    s->data = NULL;
    s->len  = 0;
    s->cap  = 0;
    return out;
}

bool rosie_str_append_len(RosieStr *s, const char *src, size_t n) {
    if (!s || (!src && n > 0)) return false;
    if (!str_reserve(s, n)) return false;
    if (n > 0) {
        memcpy(s->data + s->len, src, n);
        s->len += n;
    }
    s->data[s->len] = '\0';
    return true;
}

bool rosie_str_append(RosieStr *s, const char *src) {
    if (!src) return true;
    return rosie_str_append_len(s, src, strlen(src));
}

bool rosie_str_append_char(RosieStr *s, char c) {
    return rosie_str_append_len(s, &c, 1);
}

bool rosie_str_append_utf8(RosieStr *s, uint32_t cp) {
    char buf[4];
    size_t n = rosie_utf8_encode(cp, buf);
    return n > 0 ? rosie_str_append_len(s, buf, n) : false;
}

bool rosie_str_append_fmt(RosieStr *s, const char *fmt, ...) {
    if (!s || !fmt) return false;
    va_list ap1, ap2;
    va_start(ap1, fmt);
    va_copy(ap2, ap1);
    int need = vsnprintf(NULL, 0, fmt, ap1);
    va_end(ap1);
    if (need < 0) {
        va_end(ap2);
        return false;
    }
    if (!str_reserve(s, (size_t)need)) {
        va_end(ap2);
        return false;
    }
    vsnprintf(s->data + s->len, (size_t)need + 1, fmt, ap2);
    va_end(ap2);
    s->len += (size_t)need;
    return true;
}

/* ---------- String helpers ---------- */

char *rosie_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n + 1);
    return out;
}

char *rosie_strndup(const char *s, size_t n) {
    if (!s) return NULL;
    size_t real_n = 0;
    while (real_n < n && s[real_n] != '\0') real_n++;
    char *out = (char *)malloc(real_n + 1);
    if (!out) return NULL;
    memcpy(out, s, real_n);
    out[real_n] = '\0';
    return out;
}

char *rosie_asprintf(const char *fmt, ...) {
    if (!fmt) return NULL;
    va_list ap1, ap2;
    va_start(ap1, fmt);
    va_copy(ap2, ap1);
    int need = vsnprintf(NULL, 0, fmt, ap1);
    va_end(ap1);
    if (need < 0) {
        va_end(ap2);
        return NULL;
    }
    char *out = (char *)malloc((size_t)need + 1);
    if (!out) {
        va_end(ap2);
        return NULL;
    }
    vsnprintf(out, (size_t)need + 1, fmt, ap2);
    va_end(ap2);
    return out;
}

char *rosie_str_trim_inplace(char *s) {
    if (!s) return NULL;
    char *start = s;
    while (*start && isspace((unsigned char)*start)) start++;
    size_t len = strlen(start);
    while (len > 0 && isspace((unsigned char)start[len - 1])) len--;
    if (start != s) memmove(s, start, len);
    s[len] = '\0';
    return s;
}

size_t rosie_strlcpy(char *dst, const char *src, size_t cap) {
    if (!src) src = "";
    size_t slen = strlen(src);
    if (dst && cap > 0) {
        size_t copy = (slen >= cap) ? (cap - 1) : slen;
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return slen;
}

bool rosie_str_eq(const char *a, const char *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    return strcmp(a, b) == 0;
}

bool rosie_str_ieq(const char *a, const char *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}

bool rosie_str_starts_with(const char *s, const char *prefix) {
    if (!s || !prefix) return false;
    size_t plen = strlen(prefix);
    return strncmp(s, prefix, plen) == 0;
}

bool rosie_str_ends_with(const char *s, const char *suffix) {
    if (!s || !suffix) return false;
    size_t slen = strlen(s);
    size_t tlen = strlen(suffix);
    if (tlen > slen) return false;
    return memcmp(s + (slen - tlen), suffix, tlen) == 0;
}

bool rosie_str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0u;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

bool rosie_str_starts_with_ci(const char *s, const char *pfx) {
    if (!s || !pfx) return false;
    while (*pfx) {
        if (!*s) return false;
        if (tolower((unsigned char)*s) != tolower((unsigned char)*pfx)) return false;
        s++;
        pfx++;
    }
    return true;
}

bool rosie_str_ends_with_ci(const char *s, const char *sfx) {
    if (!s || !sfx) return false;
    size_t slen = strlen(s);
    size_t nlen = strlen(sfx);
    if (nlen > slen) return false;
    return rosie_str_ieq(s + (slen - nlen), sfx);
}

uint64_t rosie_hash_fnv1a64(const void *data, size_t len) {
    uint64_t h = UINT64_C(14695981039346656037);
    if (!data || len == 0u) return h;
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0u; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

void rosie_hex_encode(const uint8_t *in, size_t n, char *out) {
    if (!out) return;
    static const char kHex[] = "0123456789abcdef";
    if (!in && n > 0u) {
        out[0] = '\0';
        return;
    }
    for (size_t i = 0u; i < n; i++) {
        out[i * 2u]      = kHex[(in[i] >> 4) & 0x0Fu];
        out[i * 2u + 1u] = kHex[in[i] & 0x0Fu];
    }
    out[n * 2u] = '\0';
}

/* Locale-independent C decimal parser (never breaks when LC_NUMERIC uses ','). */
double rosie_parse_double_c(const char *s) {
    if (!s) return 0.0;
    while (*s && isspace((unsigned char)*s)) s++;
    double sign = 1.0;
    if (*s == '-') { sign = -1.0; s++; }
    else if (*s == '+') { s++; }

    double val = 0.0;
    while (*s >= '0' && *s <= '9') {
        val = val * 10.0 + (double)(*s - '0');
        s++;
    }
    if (*s == '.') {
        s++;
        double frac = 0.1;
        while (*s >= '0' && *s <= '9') {
            val += (double)(*s - '0') * frac;
            frac *= 0.1;
            s++;
        }
    }
    return sign * val;
}

/* ---------- Portable UTF-8 & Unicode helpers ---------- */

uint32_t rosie_utf8_next(const char **p) {
    if (!p || !*p || **p == '\0') return 0;
    const unsigned char *s = (const unsigned char *)*p;
    unsigned char c0 = s[0];
    if (c0 < 0x80) {
        *p += 1;
        return c0;
    }
    if ((c0 & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c0 & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
        *p += 2;
        return cp;
    }
    if ((c0 & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c0 & 0x0F) << 12) |
                      ((uint32_t)(s[1] & 0x3F) << 6)  |
                      (uint32_t)(s[2] & 0x3F);
        *p += 3;
        return cp;
    }
    if ((c0 & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c0 & 0x07) << 18) |
                      ((uint32_t)(s[1] & 0x3F) << 12) |
                      ((uint32_t)(s[2] & 0x3F) << 6)  |
                      (uint32_t)(s[3] & 0x3F);
        *p += 4;
        return cp;
    }
    *p += 1;
    return 0xFFFD;
}

size_t rosie_utf8_encode(uint32_t cp, char out[4]) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp <= 0x10FFFF) {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

size_t rosie_utf8_strlen(const char *s) {
    if (!s) return 0;
    size_t count = 0;
    const char *p = s;
    while (rosie_utf8_next(&p) != 0) count++;
    return count;
}

size_t rosie_utf8_truncate_inplace(char *s, size_t max_bytes) {
    if (!s) return 0u;
    size_t len = strlen(s);
    if (len <= max_bytes) {
        /* Even when within max_bytes, trim any trailing truncated lead/continuation sequence. */
        size_t pos = 0u;
        while (pos < len) {
            unsigned char b = (unsigned char)s[pos];
            size_t clen = 1u;
            if (b < 0x80u) clen = 1u;
            else if ((b & 0xE0u) == 0xC0u) clen = 2u;
            else if ((b & 0xF0u) == 0xE0u) clen = 3u;
            else if ((b & 0xF8u) == 0xF0u) clen = 4u;
            else break;
            if (pos + clen > len) break;
            bool ok = true;
            for (size_t k = 1u; k < clen; k++) {
                if (((unsigned char)s[pos + k] & 0xC0u) != 0x80u) { ok = false; break; }
            }
            if (!ok) break;
            pos += clen;
        }
        s[pos] = '\0';
        return pos;
    }
    size_t pos = 0u;
    while (pos < max_bytes) {
        unsigned char b = (unsigned char)s[pos];
        size_t clen = 1u;
        if (b < 0x80u) clen = 1u;
        else if ((b & 0xE0u) == 0xC0u) clen = 2u;
        else if ((b & 0xF0u) == 0xE0u) clen = 3u;
        else if ((b & 0xF8u) == 0xF0u) clen = 4u;
        else break;
        if (pos + clen > max_bytes) break;
        bool ok = true;
        for (size_t k = 1u; k < clen; k++) {
            if (((unsigned char)s[pos + k] & 0xC0u) != 0x80u) { ok = false; break; }
        }
        if (!ok) break;
        pos += clen;
    }
    s[pos] = '\0';
    return pos;
}

/* Locale-independent Unicode lowercase covering ASCII, Latin-1, Turkish, Central European, Cyrillic. */
uint32_t rosie_unichar_tolower(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') return cp + 32;
    /* Latin-1 Supplement uppercase: À..Ö (0xC0..0xD6), Ø..Þ (0xD8..0xDE) */
    if ((cp >= 0x00C0 && cp <= 0x00D6) || (cp >= 0x00D8 && cp <= 0x00DE)) return cp + 32;
    /* Turkish capital dotted İ (U+0130) -> plain ASCII 'i' (zero combining U+0307!). */
    if (cp == 0x0130) return 'i';
    /* Latin Extended-A alternating upper/lower pairs (Ğ/ğ, Ş/ş, Ć/ć, Ł/ł, etc.) */
    if (cp >= 0x0100 && cp <= 0x012E && (cp % 2) == 0) return cp + 1;
    if (cp >= 0x0132 && cp <= 0x0136 && (cp % 2) == 0) return cp + 1;
    if (cp >= 0x0139 && cp <= 0x0147 && (cp % 2) == 1) return cp + 1;
    if (cp >= 0x014A && cp <= 0x0176 && (cp % 2) == 0) return cp + 1;
    if (cp == 0x0178) return 0x00FF; /* Ÿ -> ÿ */
    if (cp >= 0x0179 && cp <= 0x017D && (cp % 2) == 1) return cp + 1;
    /* Cyrillic uppercase: А..Я (0x0410..0x042F), Ё (0x0401) */
    if (cp >= 0x0410 && cp <= 0x042F) return cp + 32;
    if (cp >= 0x0400 && cp <= 0x040F) return cp + 0x50;
    return cp;
}

bool rosie_unichar_is_space(uint32_t cp) {
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f' || cp == '\v' ||
           cp == 0x00A0 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x3000;
}

bool rosie_unichar_is_punct(uint32_t cp) {
    if (cp < 0x80) return ispunct((unsigned char)cp) != 0;
    /* General punctuation, smart quotes, dashes, ellipsis, CJK punctuation */
    if (cp >= 0x00A1 && cp <= 0x00BF) return true;
    if (cp >= 0x2010 && cp <= 0x206F) return true;
    if (cp >= 0x3001 && cp <= 0x303F) return true;
    if (cp >= 0xFF01 && cp <= 0xFF0F) return true;
    return false;
}

bool rosie_unichar_is_alnum(uint32_t cp) {
    if (cp == 0 || cp == 0xFFFD || cp == 0x0307) return false;
    if (cp < 0x80) return isalnum((unsigned char)cp) != 0;
    if (rosie_unichar_is_space(cp) || rosie_unichar_is_punct(cp)) return false;
    /* Latin, Greek, Cyrillic, Arabic, CJK, Hangul, etc. */
    if (cp >= 0x00C0 && cp <= 0x02AF) return true;
    if (cp >= 0x0370 && cp <= 0x052F) return true;
    if (cp >= 0x0600 && cp <= 0x06FF) return true;
    if (cp >= 0x3040 && cp <= 0x9FFF) return true;
    if (cp >= 0xAC00 && cp <= 0xD7AF) return true;
    return false;
}

char *rosie_utf8_tolower(const char *s) {
    if (!s || !*s) return rosie_strdup("");
    RosieStr out;
    rosie_str_init(&out, strlen(s) + 8);
    const char *p = s;
    uint32_t cp = 0;
    while ((cp = rosie_utf8_next(&p)) != 0) {
        if (cp == 0x0307) continue; /* drop orphan combining dot above */
        rosie_str_append_utf8(&out, rosie_unichar_tolower(cp));
    }
    return rosie_str_take(&out);
}

/* ---------- RosieVec ---------- */

void rosie_vec_init(RosieVec *v, RosieFreeFn free_fn) {
    if (!v) return;
    v->items   = NULL;
    v->len     = 0;
    v->cap     = 0;
    v->free_fn = free_fn;
}

void rosie_vec_reset(RosieVec *v) {
    if (!v) return;
    if (v->free_fn) {
        for (size_t i = 0; i < v->len; i++) {
            v->free_fn(v->items[i]);
        }
    }
    v->len = 0;
}

void rosie_vec_clear(RosieVec *v) {
    if (!v) return;
    rosie_vec_reset(v);
    free(v->items);
    v->items = NULL;
    v->cap   = 0;
}

bool rosie_vec_push(RosieVec *v, void *item) {
    if (!v) return false;
    if (v->len >= v->cap) {
        size_t new_cap = (v->cap > 0) ? (v->cap * 2) : 16;
        void **buf = (void **)realloc(v->items, new_cap * sizeof(void *));
        if (!buf) return false;
        v->items = buf;
        v->cap   = new_cap;
    }
    v->items[v->len++] = item;
    return true;
}

/* ---------- RosieMap (FNV-1a 64-bit open addressing) ---------- */

static uint64_t fnv1a_hash(const char *s) {
    uint64_t h = rosie_hash_fnv1a64(s, strlen(s));
    return h ? h : 1ULL;
}

void rosie_map_init(RosieMap *m, RosieFreeFn val_free) {
    if (!m) return;
    m->slots    = NULL;
    m->cap      = 0;
    m->len      = 0;
    m->val_free = val_free;
}

void rosie_map_clear(RosieMap *m) {
    if (!m) return;
    for (size_t i = 0; i < m->cap; i++) {
        if (m->slots[i].state == 1) {
            free(m->slots[i].key);
            if (m->val_free) m->val_free(m->slots[i].val);
        }
    }
    free(m->slots);
    m->slots = NULL;
    m->cap   = 0;
    m->len   = 0;
}

static bool map_rehash(RosieMap *m, size_t new_cap) {
    RosieMapSlot *ns = (RosieMapSlot *)calloc(new_cap, sizeof(RosieMapSlot));
    if (!ns) return false;
    size_t mask = new_cap - 1;
    for (size_t i = 0; i < m->cap; i++) {
        if (m->slots[i].state != 1) continue;
        size_t idx = (size_t)(m->slots[i].hash & mask);
        while (ns[idx].state == 1) idx = (idx + 1) & mask;
        ns[idx] = m->slots[i];
    }
    free(m->slots);
    m->slots = ns;
    m->cap   = new_cap;
    return true;
}

bool rosie_map_set(RosieMap *m, const char *key, void *val) {
    if (!m || !key) return false;
    if (m->cap == 0 || (m->len + 1) * 10 >= m->cap * 7) {
        size_t new_cap = (m->cap > 0) ? (m->cap * 2) : 32;
        if (!map_rehash(m, new_cap)) return false;
    }
    uint64_t h = fnv1a_hash(key);
    size_t mask = m->cap - 1;
    size_t idx = (size_t)(h & mask);
    size_t first_tomb = m->cap;

    for (;;) {
        RosieMapSlot *sl = &m->slots[idx];
        if (sl->state == 0) {
            size_t dst = (first_tomb < m->cap) ? first_tomb : idx;
            m->slots[dst].key   = rosie_strdup(key);
            m->slots[dst].val   = val;
            m->slots[dst].hash  = h;
            m->slots[dst].state = 1;
            m->len++;
            return true;
        }
        if (sl->state == 1 && sl->hash == h && strcmp(sl->key, key) == 0) {
            if (m->val_free && sl->val != val) m->val_free(sl->val);
            sl->val = val;
            return true;
        }
        if (sl->state == 2 && first_tomb == m->cap) {
            first_tomb = idx;
        }
        idx = (idx + 1) & mask;
    }
}

void *rosie_map_get(const RosieMap *m, const char *key) {
    if (!m || !key || m->cap == 0) return NULL;
    uint64_t h = fnv1a_hash(key);
    size_t mask = m->cap - 1;
    size_t idx = (size_t)(h & mask);
    for (size_t probes = 0; probes < m->cap; probes++) {
        const RosieMapSlot *sl = &m->slots[idx];
        if (sl->state == 0) return NULL;
        if (sl->state == 1 && sl->hash == h && strcmp(sl->key, key) == 0) {
            return sl->val;
        }
        idx = (idx + 1) & mask;
    }
    return NULL;
}

bool rosie_map_has(const RosieMap *m, const char *key) {
    if (!m || !key || m->cap == 0) return false;
    uint64_t h = fnv1a_hash(key);
    size_t mask = m->cap - 1;
    size_t idx = (size_t)(h & mask);
    for (size_t probes = 0; probes < m->cap; probes++) {
        const RosieMapSlot *sl = &m->slots[idx];
        if (sl->state == 0) return false;
        if (sl->state == 1 && sl->hash == h && strcmp(sl->key, key) == 0) {
            return true;
        }
        idx = (idx + 1) & mask;
    }
    return false;
}

size_t rosie_map_count(const RosieMap *m) {
    return m ? m->len : 0;
}

/* ---------- Portable Mutex ---------- */

void rosie_mutex_init(RosieMutex *m) {
    if (!m) return;
#ifdef _WIN32
    CRITICAL_SECTION *cs = (CRITICAL_SECTION *)malloc(sizeof(CRITICAL_SECTION));
    if (cs) InitializeCriticalSection(cs);
    m->impl = cs;
#else
    pthread_mutex_t *pm = (pthread_mutex_t *)malloc(sizeof(pthread_mutex_t));
    if (pm) pthread_mutex_init(pm, NULL);
    m->impl = pm;
#endif
}

void rosie_mutex_lock(RosieMutex *m) {
    if (!m || !m->impl) return;
#ifdef _WIN32
    EnterCriticalSection((CRITICAL_SECTION *)m->impl);
#else
    pthread_mutex_lock((pthread_mutex_t *)m->impl);
#endif
}

void rosie_mutex_unlock(RosieMutex *m) {
    if (!m || !m->impl) return;
#ifdef _WIN32
    LeaveCriticalSection((CRITICAL_SECTION *)m->impl);
#else
    pthread_mutex_unlock((pthread_mutex_t *)m->impl);
#endif
}

void rosie_mutex_destroy(RosieMutex *m) {
    if (!m || !m->impl) return;
#ifdef _WIN32
    DeleteCriticalSection((CRITICAL_SECTION *)m->impl);
    free(m->impl);
#else
    pthread_mutex_destroy((pthread_mutex_t *)m->impl);
    free(m->impl);
#endif
    m->impl = NULL;
}

/* ---------- Time & Environment ---------- */

int64_t rosie_time_monotonic_us(void) {
#ifdef _WIN32
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (int64_t)((now.QuadPart * 1000000LL) / freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)(ts.tv_nsec / 1000LL);
#endif
}

int64_t rosie_time_wall_secs(void) {
    return (int64_t)time(NULL);
}

void rosie_sleep_ms(uint32_t ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec req = {
        .tv_sec  = (time_t)(ms / 1000U),
        .tv_nsec = (long)((ms % 1000U) * 1000000UL),
    };
    nanosleep(&req, NULL);
#endif
}

const char *rosie_env(const char *name) {
    if (!name || !*name) return NULL;
    return getenv(name);
}

/* ---------- Portable Filesystem ---------- */

bool rosie_fs_exists(const char *path) {
    if (!path || !*path) return false;
#ifdef _WIN32
    return _access(path, 0) == 0;
#else
    return access(path, F_OK) == 0;
#endif
}

bool rosie_fs_is_abs(const char *path) {
    if (!path || !*path) return false;
#ifdef _WIN32
    if ((isalpha((unsigned char)path[0]) && path[1] == ':') ||
        (path[0] == '\\' && path[1] == '\\') || path[0] == '/') {
        return true;
    }
    return false;
#else
    return path[0] == '/';
#endif
}

bool rosie_fs_mkdir_p(const char *dir) {
    if (!dir || !*dir) return false;
    char *copy = rosie_strdup(dir);
    if (!copy) return false;
    size_t len = strlen(copy);
    while (len > 1 && (copy[len - 1] == '/' || copy[len - 1] == '\\')) {
        copy[--len] = '\0';
    }
    for (char *p = copy + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
#ifdef _WIN32
            (void)_mkdir(copy);
#else
            (void)mkdir(copy, 0700);
#endif
            *p = saved;
        }
    }
#ifdef _WIN32
    int rc = _mkdir(copy);
#else
    int rc = mkdir(copy, 0700);
#endif
    bool ok = (rc == 0 || errno == EEXIST);
    free(copy);
    return ok;
}

char *rosie_fs_read_file(const char *path, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!path || !*path) return NULL;
#ifdef _WIN32
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;

    RosieStr buf;
    rosie_str_init(&buf, 4096);
    char chunk[4096];
    size_t nr = 0;
    while ((nr = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (!rosie_str_append_len(&buf, chunk, nr)) {
            fclose(f);
            rosie_str_clear(&buf);
            return NULL;
        }
    }
    fclose(f);
    if (out_len) *out_len = buf.len;
    return rosie_str_take(&buf);
#else
    int oflags = O_RDONLY;
#  ifdef O_CLOEXEC
    oflags |= O_CLOEXEC;
#  endif
    int fd = -1;
    do {
        fd = open(path, oflags);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return NULL;
#  ifndef O_CLOEXEC
    {
        int fl = fcntl(fd, F_GETFD);
        if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
    }
#  endif

    RosieStr buf;
    rosie_str_init(&buf, 4096);
    char chunk[4096];
    for (;;) {
        ssize_t nr = read(fd, chunk, sizeof(chunk));
        if (nr < 0) {
            if (errno == EINTR) continue;
            close(fd);
            rosie_str_clear(&buf);
            return NULL;
        }
        if (nr == 0) break;
        if (!rosie_str_append_len(&buf, chunk, (size_t)nr)) {
            close(fd);
            rosie_str_clear(&buf);
            return NULL;
        }
    }
    close(fd);
    if (out_len) *out_len = buf.len;
    return rosie_str_take(&buf);
#endif
}

static _Atomic uint64_t g_atomic_write_seq = 0u;

bool rosie_fs_write_atomic_mode(const char *path, const char *data, size_t len, unsigned int mode) {
    if (!path || !data) return false;
#ifdef _WIN32
    (void)mode;
    unsigned long pid = (unsigned long)GetCurrentProcessId();
    uint64_t mono = (uint64_t)rosie_time_monotonic_us();
    char *tmp = NULL;
    int fd = -1;
    for (int attempt = 0; attempt < 16; attempt++) {
        uint64_t seq = atomic_fetch_add_explicit(&g_atomic_write_seq, 1u, memory_order_relaxed) + 1u;
        tmp = rosie_asprintf("%s.tmp.%lu.%llu.%llu", path, pid,
                             (unsigned long long)seq, (unsigned long long)mono);
        if (!tmp) return false;
        fd = _open(tmp, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
        if (fd >= 0) break;
        int err = errno;
        free(tmp);
        tmp = NULL;
        if (err != EEXIST) return false;
    }
    if (fd < 0 || !tmp) return false;

    size_t written = 0u;
    bool ok = true;
    while (written < len) {
        size_t rem = len - written;
        unsigned int chunk = (rem > 0x40000000u) ? 0x40000000u : (unsigned int)rem;
        int w = _write(fd, data + written, chunk);
        if (w <= 0) {
            ok = false;
            break;
        }
        written += (size_t)w;
    }
    if (ok) (void)_commit(fd);
    if (_close(fd) != 0) ok = false;
    if (!ok) {
        remove(tmp);
        free(tmp);
        return false;
    }
    BOOL moved = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING);
    if (!moved) {
        remove(tmp);
        free(tmp);
        return false;
    }
    free(tmp);
    return true;
#else
    unsigned long pid = (unsigned long)getpid();
    uint64_t mono = (uint64_t)rosie_time_monotonic_us();
    int oflags = O_WRONLY | O_CREAT | O_EXCL;
#  ifdef O_NOFOLLOW
    oflags |= O_NOFOLLOW;
#  endif
#  ifdef O_CLOEXEC
    oflags |= O_CLOEXEC;
#  endif
    mode_t fmode = (mode_t)(mode & 0777u);
    if (fmode == 0) fmode = (mode_t)0600;

    char *tmp = NULL;
    int fd = -1;
    for (int attempt = 0; attempt < 16; attempt++) {
        uint64_t seq = atomic_fetch_add_explicit(&g_atomic_write_seq, 1u, memory_order_relaxed) + 1u;
        tmp = rosie_asprintf("%s.tmp.%lu.%llu.%llu", path, pid,
                             (unsigned long long)seq, (unsigned long long)mono);
        if (!tmp) return false;
        do {
            fd = open(tmp, oflags, fmode);
        } while (fd < 0 && errno == EINTR);
        if (fd >= 0) break;
        int err = errno;
        free(tmp);
        tmp = NULL;
        if (err != EEXIST) return false;
    }
    if (fd < 0 || !tmp) return false;
#  ifndef O_CLOEXEC
    {
        int fl = fcntl(fd, F_GETFD);
        if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
    }
#  endif

    size_t written = 0u;
    bool ok = true;
    while (written < len) {
        ssize_t w = write(fd, data + written, len - written);
        if (w < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        if (w == 0) {
            ok = false;
            break;
        }
        written += (size_t)w;
    }
    if (ok && fsync(fd) != 0 && errno != EINVAL && errno != EROFS) {
        ok = false;
    }
    if (close(fd) != 0) ok = false;
    if (!ok) {
        (void)unlink(tmp);
        free(tmp);
        return false;
    }
    if (rename(tmp, path) != 0) {
        (void)unlink(tmp);
        free(tmp);
        return false;
    }
    free(tmp);
    return true;
#endif
}

bool rosie_fs_write_atomic(const char *path, const char *data, size_t len) {
    return rosie_fs_write_atomic_mode(path, data, len, 0600u);
}

bool rosie_fs_unlink(const char *path) {
    if (!path || !*path) return false;
    return remove(path) == 0;
}

int64_t rosie_fs_mtime_us(const char *path) {
    if (!path || !*path) return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
#if defined(_WIN32)
    return (int64_t)st.st_mtime * 1000000LL;
#elif defined(__APPLE__)
    return (int64_t)st.st_mtimespec.tv_sec * 1000000LL + (int64_t)(st.st_mtimespec.tv_nsec / 1000LL);
#else
    return (int64_t)st.st_mtim.tv_sec * 1000000LL + (int64_t)(st.st_mtim.tv_nsec / 1000LL);
#endif
}

char *rosie_fs_join(const char *a, const char *b) {
    if (!a || !*a) return rosie_strdup(b ? b : "");
    if (!b || !*b) return rosie_strdup(a);
    size_t alen = strlen(a);
    bool has_sep = (a[alen - 1] == '/' || a[alen - 1] == '\\');
    while (*b == '/' || *b == '\\') b++;
    return has_sep
        ? rosie_asprintf("%s%s", a, b)
        : rosie_asprintf("%s%c%s", a, ROSIE_PATH_SEP, b);
}

char *rosie_fs_join3(const char *a, const char *b, const char *c) {
    char *ab = rosie_fs_join(a, b);
    if (!ab) return NULL;
    char *abc = rosie_fs_join(ab, c);
    free(ab);
    return abc;
}

char *rosie_fs_dirname(const char *path) {
    if (!path || !*path) return rosie_strdup(".");
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
#endif
    if (!slash) return rosie_strdup(".");
    if (slash == path) return rosie_strdup("/");
    return rosie_strndup(path, (size_t)(slash - path));
}

char *rosie_user_config_dir(void) {
#ifdef _WIN32
    const char *app = rosie_env("APPDATA");
    if (app && *app) return rosie_strdup(app);
    const char *prof = rosie_env("USERPROFILE");
    return rosie_strdup(prof ? prof : ".");
#elif defined(__APPLE__)
    const char *home = rosie_env("HOME");
    return rosie_fs_join(home ? home : ".", "Library/Application Support");
#else
    const char *xdg = rosie_env("XDG_CONFIG_HOME");
    if (xdg && *xdg) return rosie_strdup(xdg);
    const char *home = rosie_env("HOME");
    return rosie_fs_join(home ? home : ".", ".config");
#endif
}

char *rosie_user_data_dir(void) {
#ifdef _WIN32
    const char *app = rosie_env("LOCALAPPDATA");
    if (app && *app) return rosie_strdup(app);
    return rosie_user_config_dir();
#elif defined(__APPLE__)
    const char *home = rosie_env("HOME");
    return rosie_fs_join(home ? home : ".", "Library/Application Support");
#else
    const char *xdg = rosie_env("XDG_DATA_HOME");
    if (xdg && *xdg) return rosie_strdup(xdg);
    const char *home = rosie_env("HOME");
    return rosie_fs_join(home ? home : ".", ".local/share");
#endif
}

char *rosie_user_runtime_dir(void) {
#ifdef _WIN32
    const char *tmp = rosie_env("TEMP");
    return rosie_strdup(tmp ? tmp : ".");
#else
    const char *xdg = rosie_env("XDG_RUNTIME_DIR");
    if (xdg && *xdg) return rosie_strdup(xdg);
    const char *tmp = rosie_env("TMPDIR");
    return rosie_strdup(tmp ? tmp : "/tmp");
#endif
}

/* ---------- Minimal JSON Helpers ---------- */

bool rosie_json_append_escaped(RosieStr *s, const char *raw) {
    if (!s || !raw) return false;
    for (const unsigned char *p = (const unsigned char *)raw; *p; p++) {
        unsigned char c = *p;
        if (c == '"')       rosie_str_append(s, "\\\"");
        else if (c == '\\') rosie_str_append(s, "\\\\");
        else if (c == '\n') rosie_str_append(s, "\\n");
        else if (c == '\r') rosie_str_append(s, "\\r");
        else if (c == '\t') rosie_str_append(s, "\\t");
        else if (c < 0x20)  rosie_str_append_fmt(s, "\\u%04x", (unsigned int)c);
        else                rosie_str_append_char(s, (char)c);
    }
    return true;
}

static const char *json_skip_ws(const char *p) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

const char *rosie_json_find_llm_object(const char *raw) {
    if (!raw || !*raw) return NULL;
    const char *scan = raw;
    /* Advance past any closing reasoning tag (`</think>`, `</thought>`, `<|/thought|>`) */
    static const char *const k_close_tags[] = { "</think>", "</thought>", "<|/thought|>" };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_close_tags); i++) {
        const char *hit = NULL;
        const char *p = scan;
        while ((p = strstr(p, k_close_tags[i])) != NULL) {
            hit = p + strlen(k_close_tags[i]);
            p = hit;
        }
        if (hit && hit > scan) scan = hit;
    }
    /* Prefer JSON object after reasoning/fences; fall back to first object in raw if needed */
    const char *obj = strchr(scan, '{');
    if (!obj && scan != raw) obj = strchr(raw, '{');
    return obj;
}

static void buf_append_utf8(char *out, size_t cap, size_t *pos, uint32_t cp) {
    if (!out || !pos || cap == 0u) return;
    if (cp < 0x80u) {
        if (*pos + 1u < cap) out[(*pos)++] = (char)cp;
    } else if (cp < 0x800u) {
        if (*pos + 2u < cap) {
            out[(*pos)++] = (char)(0xC0u | (cp >> 6));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp < 0x10000u) {
        if (*pos + 3u < cap) {
            out[(*pos)++] = (char)(0xE0u | (cp >> 12));
            out[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0x10FFFFu) {
        if (*pos + 4u < cap) {
            out[(*pos)++] = (char)(0xF0u | (cp >> 18));
            out[(*pos)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            out[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
}

/* Find `"key":` at the current JSON object's top level (depth 0 only).
 * Skips string values and nested `{}`/`[]` so `"action":"key"` NEVER collides with `"key":"Escape"`. */
const char *rosie_json_find_key_shallow(const char *obj, const char *key) {
    if (!obj || !key || !*key) return NULL;
    const char *p = json_skip_ws(obj);
    if (*p == '{') p++;
    size_t klen = strlen(key);
    int depth = 0;

    while (*p) {
        p = json_skip_ws(p);
        if (!*p) break;
        if (*p == '}') {
            if (depth == 0) return NULL;
            depth--;
            p++;
            continue;
        }
        if (*p == '{' || *p == '[') { depth++; p++; continue; }
        if (*p == ']') { if (depth > 0) depth--; p++; continue; }
        if (*p == '"') {
            const char *kstart = p + 1;
            p++;
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) p++;
                p++;
            }
            size_t got_len = (size_t)(p - kstart);
            if (*p == '"') p++;
            p = json_skip_ws(p);
            if (depth == 0 && *p == ':') {
                p = json_skip_ws(p + 1);
                if (got_len == klen && memcmp(kstart, key, klen) == 0) {
                    return p;
                }
            }
            continue;
        }
        p++;
    }
    return NULL;
}

bool rosie_json_parse_string_buf(const char *val_ptr, char *out, size_t out_cap) {
    if (!val_ptr || !out || out_cap == 0u) return false;
    out[0] = '\0';
    const char *p = json_skip_ws(val_ptr);
    if (*p != '"') return false;
    p++;

    size_t o = 0u;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            char c = *p++;
            if (c == 'n')      { if (o + 1u < out_cap) out[o++] = '\n'; }
            else if (c == 'r') { if (o + 1u < out_cap) out[o++] = '\r'; }
            else if (c == 't') { if (o + 1u < out_cap) out[o++] = '\t'; }
            else if (c == 'u' && p[0] && p[1] && p[2] && p[3]) {
                bool hex_ok = true;
                uint32_t cp = 0u;
                for (int i = 0; i < 4; i++) {
                    char h = p[i];
                    cp <<= 4;
                    if (h >= '0' && h <= '9')      cp |= (uint32_t)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (uint32_t)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (uint32_t)(h - 'A' + 10);
                    else { hex_ok = false; break; }
                }
                if (hex_ok) {
                    p += 4;
                    if (cp >= 0x20u || cp == '\n' || cp == '\r' || cp == '\t') {
                        buf_append_utf8(out, out_cap, &o, cp);
                    }
                }
            } else {
                if (o + 1u < out_cap) out[o++] = c;
            }
        } else {
            if (o + 1u < out_cap) out[o++] = *p;
            p++;
        }
    }
    out[o] = '\0';
    return true;
}

bool rosie_json_get_str(const char *obj, const char *key, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return false;
    out[0] = '\0';
    const char *v = rosie_json_find_key_shallow(obj, key);
    return v && rosie_json_parse_string_buf(v, out, out_cap);
}

bool rosie_json_get_int(const char *obj, const char *key, int64_t *out_val) {
    const char *v = rosie_json_find_key_shallow(obj, key);
    if (!v || !out_val) return false;
    if (!(*v == '-' || isdigit((unsigned char)*v))) return false;
    char *end = NULL;
    long long val = strtoll(v, &end, 10);
    if (end == v) return false;
    *out_val = (int64_t)val;
    return true;
}

bool rosie_json_get_bool(const char *obj, const char *key, bool *out_val) {
    const char *v = rosie_json_find_key_shallow(obj, key);
    if (!v || !out_val) return false;
    if (strncmp(v, "true", 4) == 0 && !isalnum((unsigned char)v[4])) {
        *out_val = true;
        return true;
    }
    if (strncmp(v, "false", 5) == 0 && !isalnum((unsigned char)v[5])) {
        *out_val = false;
        return true;
    }
    return false;
}

static const char *find_json_key_value(const char *json, const char *key) {
    if (!json || !key) return NULL;
    char *needle = rosie_asprintf("\"%s\"", key);
    if (!needle) return NULL;
    size_t nlen = strlen(needle);
    const char *p = json;
    const char *found = NULL;
    while ((p = strstr(p, needle)) != NULL) {
        const char *q = p + nlen;
        while (*q && isspace((unsigned char)*q)) q++;
        if (*q == ':') {
            q++;
            while (*q && isspace((unsigned char)*q)) q++;
            found = q;
            break;
        }
        p += nlen;
    }
    free(needle);
    return found;
}

char *rosie_json_extract_string(const char *json, const char *key) {
    const char *p = find_json_key_value(json, key);
    if (!p || *p != '"') return NULL;
    p++;
    RosieStr out;
    rosie_str_init(&out, 64);
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n')       rosie_str_append_char(&out, '\n');
            else if (*p == 'r')  rosie_str_append_char(&out, '\r');
            else if (*p == 't')  rosie_str_append_char(&out, '\t');
            else if (*p == '"')  rosie_str_append_char(&out, '"');
            else if (*p == '\\') rosie_str_append_char(&out, '\\');
            else if (*p == '/')  rosie_str_append_char(&out, '/');
            else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                char hex[5] = { p[1], p[2], p[3], p[4], '\0' };
                uint32_t cp = (uint32_t)strtoul(hex, NULL, 16);
                rosie_str_append_utf8(&out, cp);
                p += 4;
            } else {
                rosie_str_append_char(&out, *p);
            }
            p++;
        } else {
            rosie_str_append_char(&out, *p++);
        }
    }
    return rosie_str_take(&out);
}

bool rosie_json_extract_int64(const char *json, const char *key, int64_t *out_val) {
    if (!out_val) return false;
    const char *p = find_json_key_value(json, key);
    if (!p) return false;
    char *end = NULL;
    long long v = strtoll(p, &end, 10);
    if (end == p) return false;
    *out_val = (int64_t)v;
    return true;
}
