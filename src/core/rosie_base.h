/* Rosie Pure C17 Core Foundation (ZERO GLib, ZERO GTK, ZERO OS-specific headers in public API).
 *
 * Provides lean, leak-free primitives shared across Linux, Windows, and macOS:
 *   - RosieStr   : growable UTF-8 string buffer
 *   - RosieVec   : dynamic pointer array
 *   - RosieMap   : string-keyed hash table
 *   - RosieMutex : portable mutex (pthread on POSIX, CRITICAL_SECTION on Win32)
 *   - UTF-8 / Unicode case-folding (locale-independent, Turkish İ-safe)
 *   - Portable filesystem, atomic file write, environment, monotonic/wall time, and JSON helpers
 *
 * Ownership rule: every function returning `char *` (unless documented "borrowed") returns a
 * heap allocation owned by the caller, freed with standard `free()`.
 */
#ifndef ROSIE_CORE_BASE_H
#define ROSIE_CORE_BASE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_ARRAY_LEN(arr) (sizeof(arr) / sizeof((arr)[0]))
#define ROSIE_CLAMP(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))

/* ---------- Growable UTF-8 string builder ---------- */
typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} RosieStr;

void  rosie_str_init(RosieStr *s, size_t initial_cap);
void  rosie_str_clear(RosieStr *s);
char *rosie_str_take(RosieStr *s); /* transfers heap char* to caller (free()), resets s */
bool  rosie_str_append_len(RosieStr *s, const char *src, size_t n);
bool  rosie_str_append(RosieStr *s, const char *src);
bool  rosie_str_append_char(RosieStr *s, char c);
bool  rosie_str_append_utf8(RosieStr *s, uint32_t cp);
bool  rosie_str_append_fmt(RosieStr *s, const char *fmt, ...);

/* ---------- String helpers ---------- */
char  *rosie_strdup(const char *s);
char  *rosie_strndup(const char *s, size_t n);
char  *rosie_asprintf(const char *fmt, ...);
char  *rosie_str_trim_inplace(char *s);
size_t rosie_strlcpy(char *dst, const char *src, size_t cap);
bool   rosie_str_eq(const char *a, const char *b);
bool   rosie_str_ieq(const char *a, const char *b);
bool   rosie_str_starts_with(const char *s, const char *prefix);
bool   rosie_str_ends_with(const char *s, const char *suffix);
bool   rosie_str_contains_ci(const char *hay, const char *needle);
bool   rosie_str_starts_with_ci(const char *s, const char *pfx);
bool   rosie_str_ends_with_ci(const char *s, const char *sfx);
uint64_t rosie_hash_fnv1a64(const void *data, size_t len);
void     rosie_hex_encode(const uint8_t *in, size_t n, char *out);
double rosie_parse_double_c(const char *s); /* locale-independent decimal '.' parser */

/* ---------- Portable UTF-8 & Unicode helpers (Turkish İ-safe, zero U+0307) ---------- */
/* Decode one UTF-8 codepoint at *p and advance *p; returns 0 at end of string. */
uint32_t rosie_utf8_next(const char **p);
size_t   rosie_utf8_encode(uint32_t cp, char out[4]);
size_t   rosie_utf8_strlen(const char *s);
/* Truncate UTF-8 string in place to at most `max_bytes` without ever slicing a multibyte codepoint. */
size_t   rosie_utf8_truncate_inplace(char *s, size_t max_bytes);
uint32_t rosie_unichar_tolower(uint32_t cp);
bool     rosie_unichar_is_alnum(uint32_t cp);
bool     rosie_unichar_is_space(uint32_t cp);
bool     rosie_unichar_is_punct(uint32_t cp);
/* Return newly allocated UTF-8 lowercase string with combining U+0307 stripped. */
char    *rosie_utf8_tolower(const char *s);

/* ---------- Dynamic pointer vector ---------- */
typedef void (*RosieFreeFn)(void *ptr);

typedef struct {
    void       **items;
    size_t       len;
    size_t       cap;
    RosieFreeFn  free_fn;
} RosieVec;

void rosie_vec_init(RosieVec *v, RosieFreeFn free_fn);
void rosie_vec_clear(RosieVec *v);        /* frees items + backing buffer */
void rosie_vec_reset(RosieVec *v);        /* frees items, keeps capacity */
bool rosie_vec_push(RosieVec *v, void *item);

/* ---------- String-keyed open-addressing hash map ---------- */
typedef struct {
    char *key;
    void *val;
    uint64_t hash;
    uint8_t  state; /* 0 = empty, 1 = occupied, 2 = tombstone */
} RosieMapSlot;

typedef struct {
    RosieMapSlot *slots;
    size_t        cap;
    size_t        len;
    RosieFreeFn   val_free;
} RosieMap;

void   rosie_map_init(RosieMap *m, RosieFreeFn val_free);
void   rosie_map_clear(RosieMap *m);
bool   rosie_map_set(RosieMap *m, const char *key, void *val); /* copies key, takes ownership of val */
void  *rosie_map_get(const RosieMap *m, const char *key);
bool   rosie_map_has(const RosieMap *m, const char *key);
size_t rosie_map_count(const RosieMap *m);

/* ---------- Portable Mutex ---------- */
typedef struct {
    void *impl;
} RosieMutex;

void rosie_mutex_init(RosieMutex *m);
void rosie_mutex_lock(RosieMutex *m);
void rosie_mutex_unlock(RosieMutex *m);
void rosie_mutex_destroy(RosieMutex *m);

/* ---------- Portable Time & Environment ---------- */
int64_t     rosie_time_monotonic_us(void);
int64_t     rosie_time_wall_secs(void);
void        rosie_sleep_ms(uint32_t ms);
const char *rosie_env(const char *name);

/* ---------- Portable Filesystem & Standard User Directories ---------- */
bool    rosie_fs_exists(const char *path);
bool    rosie_fs_is_abs(const char *path);
bool    rosie_fs_mkdir_p(const char *dir);
char   *rosie_fs_read_file(const char *path, size_t *out_len);
bool    rosie_fs_write_atomic(const char *path, const char *data, size_t len);
bool    rosie_fs_write_atomic_mode(const char *path, const char *data, size_t len, unsigned int mode);
bool    rosie_fs_unlink(const char *path);
int64_t rosie_fs_mtime_us(const char *path);
char   *rosie_fs_join(const char *a, const char *b);
char   *rosie_fs_join3(const char *a, const char *b, const char *c);
char   *rosie_fs_dirname(const char *path);

char   *rosie_user_config_dir(void);  /* ~/.config | %APPDATA% | ~/Library/Application Support */
char   *rosie_user_data_dir(void);    /* ~/.local/share | %LOCALAPPDATA% | ~/Library/Application Support */
char   *rosie_user_runtime_dir(void); /* $XDG_RUNTIME_DIR | %TEMP% | $TMPDIR */

/* ---------- Lightweight JSON Helpers (zero external JSON library) ---------- */
bool        rosie_json_append_escaped(RosieStr *s, const char *raw);
const char *rosie_json_find_llm_object(const char *raw);
const char *rosie_json_find_key_shallow(const char *obj, const char *key);
bool        rosie_json_parse_string_buf(const char *val_ptr, char *out, size_t out_cap);
bool        rosie_json_get_str(const char *obj, const char *key, char *out, size_t out_cap);
bool        rosie_json_get_int(const char *obj, const char *key, int64_t *out_val);
bool        rosie_json_get_bool(const char *obj, const char *key, bool *out_val);
char       *rosie_json_extract_string(const char *json, const char *key);
bool        rosie_json_extract_int64(const char *json, const char *key, int64_t *out_val);

/* ---------- Portable Allocator Arena / Reclaim Hints (Linux glibc / no-op elsewhere) ---------- */
void rosie_mem_configure_arenas(void);
void rosie_mem_trim(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_BASE_H */
