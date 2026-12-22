/* Volly Pure C17 Core Foundation implementation (Linux / Windows / macOS). */
#include "volly_base.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <direct.h>
  #include <io.h>
  #include <sys/stat.h>
  #include <windows.h>
  #define VOLLY_PATH_SEP '\\'
#else
  #include <pthread.h>
  #include <sys/stat.h>
  #include <time.h>
  #include <unistd.h>
  #define VOLLY_PATH_SEP '/'
#endif

/* ---------- VollyStr ---------- */

static bool str_reserve(VollyStr *s, size_t extra) {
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

void volly_str_init(VollyStr *s, size_t initial_cap) {
    if (!s) return;
    s->data = NULL;
    s->len  = 0;
    s->cap  = 0;
    str_reserve(s, initial_cap > 0 ? initial_cap : 32);
}

void volly_str_clear(VollyStr *s) {
    if (!s) return;
    free(s->data);
    s->data = NULL;
    s->len  = 0;
    s->cap  = 0;
}

char *volly_str_take(VollyStr *s) {
    if (!s) return NULL;
    if (!s->data) {
        char *empty = volly_strdup("");
        return empty;
    }
    char *out = s->data;
    s->data = NULL;
    s->len  = 0;
    s->cap  = 0;
    return out;
}

bool volly_str_append_len(VollyStr *s, const char *src, size_t n) {
    if (!s || (!src && n > 0)) return false;
    if (!str_reserve(s, n)) return false;
    if (n > 0) {
        memcpy(s->data + s->len, src, n);
        s->len += n;
    }
    s->data[s->len] = '\0';
    return true;
}

bool volly_str_append(VollyStr *s, const char *src) {
    if (!src) return true;
    return volly_str_append_len(s, src, strlen(src));
}

bool volly_str_append_char(VollyStr *s, char c) {
    return volly_str_append_len(s, &c, 1);
}

bool volly_str_append_utf8(VollyStr *s, uint32_t cp) {
    char buf[4];
    size_t n = volly_utf8_encode(cp, buf);
    return n > 0 ? volly_str_append_len(s, buf, n) : false;
}

bool volly_str_append_fmt(VollyStr *s, const char *fmt, ...) {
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

char *volly_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n + 1);
    return out;
}

char *volly_strndup(const char *s, size_t n) {
    if (!s) return NULL;
    size_t real_n = 0;
    while (real_n < n && s[real_n] != '\0') real_n++;
    char *out = (char *)malloc(real_n + 1);
    if (!out) return NULL;
    memcpy(out, s, real_n);
    out[real_n] = '\0';
    return out;
}

char *volly_asprintf(const char *fmt, ...) {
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

char *volly_str_trim_inplace(char *s) {
    if (!s) return NULL;
    char *start = s;
    while (*start && isspace((unsigned char)*start)) start++;
    size_t len = strlen(start);
    while (len > 0 && isspace((unsigned char)start[len - 1])) len--;
    if (start != s) memmove(s, start, len);
    s[len] = '\0';
    return s;
}

size_t volly_strlcpy(char *dst, const char *src, size_t cap) {
    if (!src) src = "";
    size_t slen = strlen(src);
    if (dst && cap > 0) {
        size_t copy = (slen >= cap) ? (cap - 1) : slen;
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return slen;
}

bool volly_str_eq(const char *a, const char *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    return strcmp(a, b) == 0;
}

bool volly_str_ieq(const char *a, const char *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}

bool volly_str_starts_with(const char *s, const char *prefix) {
    if (!s || !prefix) return false;
    size_t plen = strlen(prefix);
    return strncmp(s, prefix, plen) == 0;
}

bool volly_str_ends_with(const char *s, const char *suffix) {
    if (!s || !suffix) return false;
    size_t slen = strlen(s);
    size_t tlen = strlen(suffix);
    if (tlen > slen) return false;
    return memcmp(s + (slen - tlen), suffix, tlen) == 0;
}

/* Locale-independent C decimal parser (never breaks when LC_NUMERIC uses ','). */
double volly_parse_double_c(const char *s) {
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

uint32_t volly_utf8_next(const char **p) {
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

size_t volly_utf8_encode(uint32_t cp, char out[4]) {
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

size_t volly_utf8_strlen(const char *s) {
    if (!s) return 0;
    size_t count = 0;
    const char *p = s;
    while (volly_utf8_next(&p) != 0) count++;
    return count;
}

/* Locale-independent Unicode lowercase covering ASCII, Latin-1, Turkish, Central European, Cyrillic. */
uint32_t volly_unichar_tolower(uint32_t cp) {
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

bool volly_unichar_is_space(uint32_t cp) {
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f' || cp == '\v' ||
           cp == 0x00A0 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x3000;
}

bool volly_unichar_is_punct(uint32_t cp) {
    if (cp < 0x80) return ispunct((unsigned char)cp) != 0;
    /* General punctuation, smart quotes, dashes, ellipsis, CJK punctuation */
    if (cp >= 0x00A1 && cp <= 0x00BF) return true;
    if (cp >= 0x2010 && cp <= 0x206F) return true;
    if (cp >= 0x3001 && cp <= 0x303F) return true;
    if (cp >= 0xFF01 && cp <= 0xFF0F) return true;
    return false;
}

bool volly_unichar_is_alnum(uint32_t cp) {
    if (cp == 0 || cp == 0xFFFD || cp == 0x0307) return false;
    if (cp < 0x80) return isalnum((unsigned char)cp) != 0;
    if (volly_unichar_is_space(cp) || volly_unichar_is_punct(cp)) return false;
    /* Latin, Greek, Cyrillic, Arabic, CJK, Hangul, etc. */
    if (cp >= 0x00C0 && cp <= 0x02AF) return true;
    if (cp >= 0x0370 && cp <= 0x052F) return true;
    if (cp >= 0x0600 && cp <= 0x06FF) return true;
    if (cp >= 0x3040 && cp <= 0x9FFF) return true;
    if (cp >= 0xAC00 && cp <= 0xD7AF) return true;
    return false;
}

char *volly_utf8_tolower(const char *s) {
    if (!s || !*s) return volly_strdup("");
    VollyStr out;
    volly_str_init(&out, strlen(s) + 8);
    const char *p = s;
    uint32_t cp = 0;
    while ((cp = volly_utf8_next(&p)) != 0) {
        if (cp == 0x0307) continue; /* drop orphan combining dot above */
        volly_str_append_utf8(&out, volly_unichar_tolower(cp));
    }
    return volly_str_take(&out);
}

/* ---------- VollyVec ---------- */

void volly_vec_init(VollyVec *v, VollyFreeFn free_fn) {
    if (!v) return;
    v->items   = NULL;
    v->len     = 0;
    v->cap     = 0;
    v->free_fn = free_fn;
}

void volly_vec_reset(VollyVec *v) {
    if (!v) return;
    if (v->free_fn) {
        for (size_t i = 0; i < v->len; i++) {
            v->free_fn(v->items[i]);
        }
    }
    v->len = 0;
}

void volly_vec_clear(VollyVec *v) {
    if (!v) return;
    volly_vec_reset(v);
    free(v->items);
    v->items = NULL;
    v->cap   = 0;
}

bool volly_vec_push(VollyVec *v, void *item) {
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

/* ---------- VollyMap (FNV-1a 64-bit open addressing) ---------- */

static uint64_t fnv1a_hash(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)*p;
        h *= 1099511628211ULL;
    }
    return h ? h : 1ULL;
}

void volly_map_init(VollyMap *m, VollyFreeFn val_free) {
    if (!m) return;
    m->slots    = NULL;
    m->cap      = 0;
    m->len      = 0;
    m->val_free = val_free;
}

void volly_map_clear(VollyMap *m) {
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

static bool map_rehash(VollyMap *m, size_t new_cap) {
    VollyMapSlot *ns = (VollyMapSlot *)calloc(new_cap, sizeof(VollyMapSlot));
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

bool volly_map_set(VollyMap *m, const char *key, void *val) {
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
        VollyMapSlot *sl = &m->slots[idx];
        if (sl->state == 0) {
            size_t dst = (first_tomb < m->cap) ? first_tomb : idx;
            m->slots[dst].key   = volly_strdup(key);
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

void *volly_map_get(const VollyMap *m, const char *key) {
    if (!m || !key || m->cap == 0) return NULL;
    uint64_t h = fnv1a_hash(key);
    size_t mask = m->cap - 1;
    size_t idx = (size_t)(h & mask);
    for (size_t probes = 0; probes < m->cap; probes++) {
        const VollyMapSlot *sl = &m->slots[idx];
        if (sl->state == 0) return NULL;
        if (sl->state == 1 && sl->hash == h && strcmp(sl->key, key) == 0) {
            return sl->val;
        }
        idx = (idx + 1) & mask;
    }
    return NULL;
}

bool volly_map_has(const VollyMap *m, const char *key) {
    if (!m || !key || m->cap == 0) return false;
    uint64_t h = fnv1a_hash(key);
    size_t mask = m->cap - 1;
    size_t idx = (size_t)(h & mask);
    for (size_t probes = 0; probes < m->cap; probes++) {
        const VollyMapSlot *sl = &m->slots[idx];
        if (sl->state == 0) return false;
        if (sl->state == 1 && sl->hash == h && strcmp(sl->key, key) == 0) {
            return true;
        }
        idx = (idx + 1) & mask;
    }
    return false;
}

size_t volly_map_count(const VollyMap *m) {
    return m ? m->len : 0;
}

/* ---------- Portable Mutex ---------- */

void volly_mutex_init(VollyMutex *m) {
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

void volly_mutex_lock(VollyMutex *m) {
    if (!m || !m->impl) return;
#ifdef _WIN32
    EnterCriticalSection((CRITICAL_SECTION *)m->impl);
#else
    pthread_mutex_lock((pthread_mutex_t *)m->impl);
#endif
}

void volly_mutex_unlock(VollyMutex *m) {
    if (!m || !m->impl) return;
#ifdef _WIN32
    LeaveCriticalSection((CRITICAL_SECTION *)m->impl);
#else
    pthread_mutex_unlock((pthread_mutex_t *)m->impl);
#endif
}

void volly_mutex_destroy(VollyMutex *m) {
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

int64_t volly_time_monotonic_us(void) {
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

int64_t volly_time_wall_secs(void) {
    return (int64_t)time(NULL);
}

void volly_sleep_ms(uint32_t ms) {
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

const char *volly_env(const char *name) {
    if (!name || !*name) return NULL;
    return getenv(name);
}

/* ---------- Portable Filesystem ---------- */

bool volly_fs_exists(const char *path) {
    if (!path || !*path) return false;
#ifdef _WIN32
    return _access(path, 0) == 0;
#else
    return access(path, F_OK) == 0;
#endif
}

bool volly_fs_is_abs(const char *path) {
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

bool volly_fs_mkdir_p(const char *dir) {
    if (!dir || !*dir) return false;
    char *copy = volly_strdup(dir);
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
            (void)mkdir(copy, 0755);
#endif
            *p = saved;
        }
    }
#ifdef _WIN32
    int rc = _mkdir(copy);
#else
    int rc = mkdir(copy, 0755);
#endif
    bool ok = (rc == 0 || errno == EEXIST);
    free(copy);
    return ok;
}

char *volly_fs_read_file(const char *path, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!path || !*path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;

    VollyStr buf;
    volly_str_init(&buf, 4096);
    char chunk[4096];
    size_t nr = 0;
    while ((nr = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (!volly_str_append_len(&buf, chunk, nr)) {
            fclose(f);
            volly_str_clear(&buf);
            return NULL;
        }
    }
    fclose(f);
    if (out_len) *out_len = buf.len;
    return volly_str_take(&buf);
}

bool volly_fs_write_atomic(const char *path, const char *data, size_t len) {
    if (!path || !data) return false;
#ifdef _WIN32
    unsigned long pid = (unsigned long)GetCurrentProcessId();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    char *tmp = volly_asprintf("%s.tmp.%lu", path, pid);
    if (!tmp) return false;

    FILE *f = fopen(tmp, "wb");
    if (!f) {
        free(tmp);
        return false;
    }
    bool wrote = (len == 0 || fwrite(data, 1, len, f) == len);
    int closed = fclose(f);
    if (!wrote || closed != 0) {
        remove(tmp);
        free(tmp);
        return false;
    }
#ifdef _WIN32
    BOOL moved = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING);
    if (!moved) {
        remove(tmp);
        free(tmp);
        return false;
    }
#else
    if (rename(tmp, path) != 0) {
        remove(tmp);
        free(tmp);
        return false;
    }
#endif
    free(tmp);
    return true;
}

bool volly_fs_unlink(const char *path) {
    if (!path || !*path) return false;
    return remove(path) == 0;
}

int64_t volly_fs_mtime_us(const char *path) {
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

char *volly_fs_join(const char *a, const char *b) {
    if (!a || !*a) return volly_strdup(b ? b : "");
    if (!b || !*b) return volly_strdup(a);
    size_t alen = strlen(a);
    bool has_sep = (a[alen - 1] == '/' || a[alen - 1] == '\\');
    while (*b == '/' || *b == '\\') b++;
    return has_sep
        ? volly_asprintf("%s%s", a, b)
        : volly_asprintf("%s%c%s", a, VOLLY_PATH_SEP, b);
}

char *volly_fs_join3(const char *a, const char *b, const char *c) {
    char *ab = volly_fs_join(a, b);
    if (!ab) return NULL;
    char *abc = volly_fs_join(ab, c);
    free(ab);
    return abc;
}

char *volly_fs_dirname(const char *path) {
    if (!path || !*path) return volly_strdup(".");
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
#endif
    if (!slash) return volly_strdup(".");
    if (slash == path) return volly_strdup("/");
    return volly_strndup(path, (size_t)(slash - path));
}

char *volly_user_config_dir(void) {
#ifdef _WIN32
    const char *app = volly_env("APPDATA");
    if (app && *app) return volly_strdup(app);
    const char *prof = volly_env("USERPROFILE");
    return volly_strdup(prof ? prof : ".");
#elif defined(__APPLE__)
    const char *home = volly_env("HOME");
    return volly_fs_join(home ? home : ".", "Library/Application Support");
#else
    const char *xdg = volly_env("XDG_CONFIG_HOME");
    if (xdg && *xdg) return volly_strdup(xdg);
    const char *home = volly_env("HOME");
    return volly_fs_join(home ? home : ".", ".config");
#endif
}

char *volly_user_data_dir(void) {
#ifdef _WIN32
    const char *app = volly_env("LOCALAPPDATA");
    if (app && *app) return volly_strdup(app);
    return volly_user_config_dir();
#elif defined(__APPLE__)
    const char *home = volly_env("HOME");
    return volly_fs_join(home ? home : ".", "Library/Application Support");
#else
    const char *xdg = volly_env("XDG_DATA_HOME");
    if (xdg && *xdg) return volly_strdup(xdg);
    const char *home = volly_env("HOME");
    return volly_fs_join(home ? home : ".", ".local/share");
#endif
}

char *volly_user_runtime_dir(void) {
#ifdef _WIN32
    const char *tmp = volly_env("TEMP");
    return volly_strdup(tmp ? tmp : ".");
#else
    const char *xdg = volly_env("XDG_RUNTIME_DIR");
    if (xdg && *xdg) return volly_strdup(xdg);
    const char *tmp = volly_env("TMPDIR");
    return volly_strdup(tmp ? tmp : "/tmp");
#endif
}

/* ---------- Minimal JSON Helpers ---------- */

bool volly_json_append_escaped(VollyStr *s, const char *raw) {
    if (!s || !raw) return false;
    for (const unsigned char *p = (const unsigned char *)raw; *p; p++) {
        unsigned char c = *p;
        if (c == '"')       volly_str_append(s, "\\\"");
        else if (c == '\\') volly_str_append(s, "\\\\");
        else if (c == '\n') volly_str_append(s, "\\n");
        else if (c == '\r') volly_str_append(s, "\\r");
        else if (c == '\t') volly_str_append(s, "\\t");
        else if (c < 0x20)  volly_str_append_fmt(s, "\\u%04x", (unsigned int)c);
        else                volly_str_append_char(s, (char)c);
    }
    return true;
}

static const char *find_json_key_value(const char *json, const char *key) {
    if (!json || !key) return NULL;
    char *needle = volly_asprintf("\"%s\"", key);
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

char *volly_json_extract_string(const char *json, const char *key) {
    const char *p = find_json_key_value(json, key);
    if (!p || *p != '"') return NULL;
    p++;
    VollyStr out;
    volly_str_init(&out, 64);
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n')       volly_str_append_char(&out, '\n');
            else if (*p == 'r')  volly_str_append_char(&out, '\r');
            else if (*p == 't')  volly_str_append_char(&out, '\t');
            else if (*p == '"')  volly_str_append_char(&out, '"');
            else if (*p == '\\') volly_str_append_char(&out, '\\');
            else if (*p == '/')  volly_str_append_char(&out, '/');
            else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                char hex[5] = { p[1], p[2], p[3], p[4], '\0' };
                uint32_t cp = (uint32_t)strtoul(hex, NULL, 16);
                volly_str_append_utf8(&out, cp);
                p += 4;
            } else {
                volly_str_append_char(&out, *p);
            }
            p++;
        } else {
            volly_str_append_char(&out, *p++);
        }
    }
    return volly_str_take(&out);
}

bool volly_json_extract_int64(const char *json, const char *key, int64_t *out_val) {
    if (!out_val) return false;
    const char *p = find_json_key_value(json, key);
    if (!p) return false;
    char *end = NULL;
    long long v = strtoll(p, &end, 10);
    if (end == p) return false;
    *out_val = (int64_t)v;
    return true;
}
