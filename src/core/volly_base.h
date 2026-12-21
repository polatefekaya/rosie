/* Volly Pure C17 Core Foundation (ZERO GLib, ZERO GTK, ZERO OS-specific headers in public API).
 *
 * Provides lean, leak-free primitives shared across Linux, Windows, and macOS:
 *   - VollyStr   : growable UTF-8 string buffer
 *   - VollyVec   : dynamic pointer array
 *   - VollyMap   : string-keyed hash table
 *   - VollyMutex : portable mutex (pthread on POSIX, CRITICAL_SECTION on Win32)
 *   - UTF-8 / Unicode case-folding (locale-independent, Turkish İ-safe)
 *   - Portable filesystem, atomic file write, environment, monotonic/wall time, and JSON helpers
 *
 * Ownership rule: every function returning `char *` (unless documented "borrowed") returns a
 * heap allocation owned by the caller, freed with standard `free()`.
 */
#ifndef VOLLY_CORE_BASE_H
#define VOLLY_CORE_BASE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOLLY_ARRAY_LEN(arr) (sizeof(arr) / sizeof((arr)[0]))
#define VOLLY_CLAMP(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))

/* ---------- Growable UTF-8 string builder ---------- */
typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} VollyStr;

void  volly_str_init(VollyStr *s, size_t initial_cap);
void  volly_str_clear(VollyStr *s);
char *volly_str_take(VollyStr *s); /* transfers heap char* to caller (free()), resets s */
bool  volly_str_append_len(VollyStr *s, const char *src, size_t n);
bool  volly_str_append(VollyStr *s, const char *src);
bool  volly_str_append_char(VollyStr *s, char c);
bool  volly_str_append_utf8(VollyStr *s, uint32_t cp);
bool  volly_str_append_fmt(VollyStr *s, const char *fmt, ...);

/* ---------- String helpers ---------- */
char  *volly_strdup(const char *s);
char  *volly_strndup(const char *s, size_t n);
char  *volly_asprintf(const char *fmt, ...);
char  *volly_str_trim_inplace(char *s);
size_t volly_strlcpy(char *dst, const char *src, size_t cap);
bool   volly_str_eq(const char *a, const char *b);
bool   volly_str_ieq(const char *a, const char *b);
bool   volly_str_starts_with(const char *s, const char *prefix);
bool   volly_str_ends_with(const char *s, const char *suffix);
double volly_parse_double_c(const char *s); /* locale-independent decimal '.' parser */

/* ---------- Portable UTF-8 & Unicode helpers (Turkish İ-safe, zero U+0307) ---------- */
/* Decode one UTF-8 codepoint at *p and advance *p; returns 0 at end of string. */
uint32_t volly_utf8_next(const char **p);
size_t   volly_utf8_encode(uint32_t cp, char out[4]);
size_t   volly_utf8_strlen(const char *s);
uint32_t volly_unichar_tolower(uint32_t cp);
bool     volly_unichar_is_alnum(uint32_t cp);
bool     volly_unichar_is_space(uint32_t cp);
bool     volly_unichar_is_punct(uint32_t cp);
/* Return newly allocated UTF-8 lowercase string with combining U+0307 stripped. */
char    *volly_utf8_tolower(const char *s);

/* ---------- Dynamic pointer vector ---------- */
typedef void (*VollyFreeFn)(void *ptr);

typedef struct {
    void       **items;
    size_t       len;
    size_t       cap;
    VollyFreeFn  free_fn;
} VollyVec;

void volly_vec_init(VollyVec *v, VollyFreeFn free_fn);
void volly_vec_clear(VollyVec *v);        /* frees items + backing buffer */
void volly_vec_reset(VollyVec *v);        /* frees items, keeps capacity */
bool volly_vec_push(VollyVec *v, void *item);

/* ---------- String-keyed open-addressing hash map ---------- */
typedef struct {
    char *key;
    void *val;
    uint64_t hash;
    uint8_t  state; /* 0 = empty, 1 = occupied, 2 = tombstone */
} VollyMapSlot;

typedef struct {
    VollyMapSlot *slots;
    size_t        cap;
    size_t        len;
    VollyFreeFn   val_free;
} VollyMap;

void   volly_map_init(VollyMap *m, VollyFreeFn val_free);
void   volly_map_clear(VollyMap *m);
bool   volly_map_set(VollyMap *m, const char *key, void *val); /* copies key, takes ownership of val */
void  *volly_map_get(const VollyMap *m, const char *key);
bool   volly_map_has(const VollyMap *m, const char *key);
size_t volly_map_count(const VollyMap *m);

/* ---------- Portable Mutex ---------- */
typedef struct {
    void *impl;
} VollyMutex;

void volly_mutex_init(VollyMutex *m);
void volly_mutex_lock(VollyMutex *m);
void volly_mutex_unlock(VollyMutex *m);
void volly_mutex_destroy(VollyMutex *m);

/* ---------- Portable Time & Environment ---------- */
int64_t     volly_time_monotonic_us(void);
int64_t     volly_time_wall_secs(void);
void        volly_sleep_ms(uint32_t ms);
const char *volly_env(const char *name);

/* ---------- Portable Filesystem & Standard User Directories ---------- */
bool    volly_fs_exists(const char *path);
bool    volly_fs_is_abs(const char *path);
bool    volly_fs_mkdir_p(const char *dir);
char   *volly_fs_read_file(const char *path, size_t *out_len);
bool    volly_fs_write_atomic(const char *path, const char *data, size_t len);
bool    volly_fs_unlink(const char *path);
int64_t volly_fs_mtime_us(const char *path);
char   *volly_fs_join(const char *a, const char *b);
char   *volly_fs_join3(const char *a, const char *b, const char *c);
char   *volly_fs_dirname(const char *path);

char   *volly_user_config_dir(void);  /* ~/.config | %APPDATA% | ~/Library/Application Support */
char   *volly_user_data_dir(void);    /* ~/.local/share | %LOCALAPPDATA% | ~/Library/Application Support */
char   *volly_user_runtime_dir(void); /* $XDG_RUNTIME_DIR | %TEMP% | $TMPDIR */

/* ---------- Lightweight JSON Helpers (zero external JSON library) ---------- */
bool  volly_json_append_escaped(VollyStr *s, const char *raw);
char *volly_json_extract_string(const char *json, const char *key);
bool  volly_json_extract_int64(const char *json, const char *key, int64_t *out_val);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_BASE_H */
