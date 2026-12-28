/* Pure C17 Local Neural Text-to-Speech Engine (`Supertone/supertonic-3` ONNX — Milestone 14).
 * ZERO GLib / ZERO GTK / ZERO espeak-ng / ZERO GPU VRAM — 100% locale-safe pure C17!
 */
#ifndef _WIN32
#  ifdef __linux__
#    ifndef _GNU_SOURCE
#      define _GNU_SOURCE
#    endif
#  else
#    ifndef _POSIX_C_SOURCE
#      define _POSIX_C_SOURCE 200809L
#    endif
#  endif
#endif
#include "core/rosie_tts.h"

#include "core/rosie_base.h"
#include "core/rosie_sound.h"

#ifdef ROSIE_HAS_ONNX
#include <onnxruntime_c_api.h>
#include "core/rosie_onnx.h"
#endif

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <pthread.h>
#  include <signal.h>
#  include <sys/stat.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  ifdef __linux__
#    include <sys/syscall.h>
#  endif
#endif

/* H-19: Portable C17 synchronization & thread primitives (MSVC/MinGW Win32 + POSIX pthreads). */
#ifdef _WIN32
typedef CRITICAL_SECTION   TtsMutex;
typedef CONDITION_VARIABLE TtsCond;
typedef HANDLE             TtsThread;

typedef struct {
    void *(*fn)(void *);
    void *arg;
} TtsWinThreadStart;

static DWORD WINAPI tts_win_thread_trampoline(LPVOID p) {
    TtsWinThreadStart *st = (TtsWinThreadStart *)p;
    void *(*fn)(void *) = st->fn;
    void *arg = st->arg;
    free(st);
    (void)fn(arg);
    return 0u;
}

static inline void tts_mutex_init(TtsMutex *m)    { InitializeCriticalSection(m); }
static inline void tts_mutex_lock(TtsMutex *m)    { EnterCriticalSection(m); }
static inline void tts_mutex_unlock(TtsMutex *m)  { LeaveCriticalSection(m); }
static inline void tts_mutex_destroy(TtsMutex *m) { DeleteCriticalSection(m); }
static inline void tts_cond_init(TtsCond *c)      { InitializeConditionVariable(c); }
static inline void tts_cond_signal(TtsCond *c)    { WakeConditionVariable(c); }
static inline void tts_cond_broadcast(TtsCond *c) { WakeAllConditionVariable(c); }
static inline void tts_cond_destroy(TtsCond *c)   { (void)c; }
static inline void tts_cond_wait(TtsCond *c, TtsMutex *m) {
    (void)SleepConditionVariableCS(c, m, INFINITE);
}
static inline void tts_cond_timedwait_ms(TtsCond *c, TtsMutex *m, uint32_t ms) {
    (void)SleepConditionVariableCS(c, m, (DWORD)ms);
}
static inline bool tts_thread_create(TtsThread *th, void *(*fn)(void *), void *arg) {
    TtsWinThreadStart *st = (TtsWinThreadStart *)malloc(sizeof(*st));
    if (!st) return false;
    st->fn = fn;
    st->arg = arg;
    HANDLE h = CreateThread(NULL, 0u, tts_win_thread_trampoline, st, 0u, NULL);
    if (!h) { free(st); return false; }
    *th = h;
    return true;
}
static inline void tts_thread_join(TtsThread th) {
    if (th) {
        (void)WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
    }
}
#else
typedef pthread_mutex_t TtsMutex;
typedef pthread_cond_t  TtsCond;
typedef pthread_t       TtsThread;

static inline void tts_mutex_init(TtsMutex *m)    { pthread_mutex_init(m, NULL); }
static inline void tts_mutex_lock(TtsMutex *m)    { pthread_mutex_lock(m); }
static inline void tts_mutex_unlock(TtsMutex *m)  { pthread_mutex_unlock(m); }
static inline void tts_mutex_destroy(TtsMutex *m) { pthread_mutex_destroy(m); }
static inline void tts_cond_init(TtsCond *c)      { pthread_cond_init(c, NULL); }
static inline void tts_cond_signal(TtsCond *c)    { pthread_cond_signal(c); }
static inline void tts_cond_broadcast(TtsCond *c) { pthread_cond_broadcast(c); }
static inline void tts_cond_destroy(TtsCond *c)   { pthread_cond_destroy(c); }
static inline void tts_cond_wait(TtsCond *c, TtsMutex *m) {
    (void)pthread_cond_wait(c, m);
}
static inline void tts_cond_timedwait_ms(TtsCond *c, TtsMutex *m, uint32_t ms) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    ts.tv_sec  += (time_t)(ms / 1000u);
    ts.tv_nsec += (long)((ms % 1000u) * 1000000u);
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    (void)pthread_cond_timedwait(c, m, &ts);
}
static inline bool tts_thread_create(TtsThread *th, void *(*fn)(void *), void *arg) {
    return pthread_create(th, NULL, fn, arg) == 0;
}
static inline void tts_thread_join(TtsThread th) {
    (void)pthread_join(th, NULL);
}
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define TTS_INDEXER_SIZE  65536u
#define TTS_STYLE_TTL_LEN (50u * 256u)
#define TTS_STYLE_DP_LEN  (8u * 16u)
#define TTS_BASE_CHUNK    512
#define TTS_COMPRESS      6
#define TTS_LDIM          24
#define TTS_LATENT_DIM    (TTS_LDIM * TTS_COMPRESS) /* 144 */
#define TTS_CHUNK_SIZE    (TTS_BASE_CHUNK * TTS_COMPRESS) /* 3072 */
#define TTS_QUEUE_CAP     16u

typedef struct {
    char           text[1536];
    char           engine[64];
    char           lang[16];
    char           voice[64];
    float          speed;
    float          volume;
    int            steps;
    RosieTtsDoneCb on_done;
    void          *userdata;
} TtsJob;

struct RosieTts {
    char            model_dir[512];
    char            engine[64];
    bool            loaded;
    bool            load_failed;
    char            loaded_voice[64];

    int32_t        *indexer;        /* 65536 unicode -> token_id (-1 = skip) */
    float          *style_ttl;      /* [1, 50, 256] */
    float          *style_dp;       /* [1, 8, 16] */
    uint64_t        rng_state;

#ifdef ROSIE_HAS_ONNX
    const OrtApi   *api;
    OrtEnv         *env;
    OrtMemoryInfo  *mem_info;
    OrtSession     *dp_sess;
    OrtSession     *enc_sess;
    OrtSession     *vec_sess;
    OrtSession     *voc_sess;
#endif

    /* H-16: `mu` protects fast queue/config/remote fields ONLY (never held across ONNX loads!).
     * `synth_mu` serializes slow ONNX model loading & inference so GTK UI queries never stall. */
    TtsMutex        mu;
    TtsMutex        synth_mu;
    TtsCond         cv;
    TtsThread       worker;
    bool            worker_alive;
    bool            shutdown_req;
    bool            prewarm_req;
    char            prewarm_voice[64];
    atomic_bool     stop_req;
    atomic_bool     speaking;
    atomic_int_fast64_t last_spoke_end_us;
    atomic_int_fast64_t last_used_us;
    RosieTtsRemoteFn remote_fn;
    void            *remote_ud;
    RosieTtsRefFn    remote_ref;
    RosieTtsUnrefFn  remote_unref;
    TtsJob          queue[TTS_QUEUE_CAP];
    size_t          q_head;
    size_t          q_count;
    RosieTtsDoneCb  stream_done_cb;
    void           *stream_done_ud;
    bool            stream_done_pending;
    bool            stream_active;
};

/* ---------- Pure-C17 Locale-Safe JSON Number Array Helpers ---------- */

char *rosie_tts_models_root_dir(void) {
    const char *env = getenv("ROSIE_TTS_MODELS_ROOT");
    if (env && *env) return rosie_strdup(env);
    char *data = rosie_user_data_dir();
    if (!data) return NULL;
    char *rdir = rosie_fs_join(data, "rosie");
    free(data);
    if (!rdir) return NULL;
    char *mdir = rosie_fs_join(rdir, "models");
    free(rdir);
    if (!mdir) return NULL;
    char *tdir = rosie_fs_join(mdir, "tts");
    free(mdir);
    return tdir;
}

bool rosie_tts_engine_dir(const char *engine_name, char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const char *eng = (engine_name && *engine_name) ? engine_name : "supertonic3";
    /* Reject path traversal characters */
    if (strstr(eng, "..") || strchr(eng, '/') || strchr(eng, '\\')) return false;
    char *root = rosie_tts_models_root_dir();
    if (!root) return false;
    char *joined = rosie_fs_join(root, eng);
    free(root);
    if (!joined) return false;
    rosie_strlcpy(out, joined, cap);
    free(joined);
    return out[0] != '\0';
}

static void extract_json_str_field(const char *json, const char *key, char *out, size_t cap) {
    if (!json || !key || !out || cap == 0u) return;
    char tmp[256];
    if (rosie_json_get_str(json, key, tmp, sizeof(tmp)) && tmp[0]) {
        rosie_strlcpy(out, tmp, cap);
    }
}

bool rosie_tts_engine_probe(const char *engine_name, RosieTtsEngineInfo *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    const char *eng = (engine_name && *engine_name) ? engine_name : "supertonic3";
    rosie_strlcpy(out->id, eng, sizeof(out->id));
    rosie_strlcpy(out->name, eng, sizeof(out->name));
    if (out->name[0] >= 'a' && out->name[0] <= 'z') out->name[0] = (char)(out->name[0] - 'a' + 'A');

    char edir[512];
    if (!rosie_tts_engine_dir(eng, edir, sizeof(edir))) return false;

    /* Read optional `engine.json` manifest (zero hardcoded model assumptions!) */
    char mpath[576];
    snprintf(mpath, sizeof(mpath), "%s/engine.json", edir);
    char *mraw = rosie_fs_read_file(mpath, NULL);
    if (mraw) {
        extract_json_str_field(mraw, "name",        out->name,        sizeof(out->name));
        extract_json_str_field(mraw, "device",      out->device,      sizeof(out->device));
        extract_json_str_field(mraw, "languages",   out->languages,   sizeof(out->languages));
        extract_json_str_field(mraw, "description", out->description, sizeof(out->description));
        extract_json_str_field(mraw, "http_url",    out->http_url,    sizeof(out->http_url));
        extract_json_str_field(mraw, "http_model",  out->http_model,  sizeof(out->http_model));
        free(mraw);
    }

    char runner[576], sup[576];
    snprintf(runner, sizeof(runner), "%s/run_tts", edir);
    snprintf(sup, sizeof(sup), "%s/onnx/vocoder.onnx", edir);
#ifndef _WIN32
    bool has_exec = (access(runner, X_OK) == 0);
#else
    bool has_exec = rosie_fs_exists(runner);
#endif
    bool has_sup  = rosie_fs_exists(sup);
    bool has_http = (out->http_url[0] != '\0');
    out->ready = has_exec || has_sup || has_http;
    if (!out->device[0]) {
        if (has_http)      rosie_strlcpy(out->device, "HTTP", sizeof(out->device));
        else if (has_sup)  rosie_strlcpy(out->device, "CPU · ONNX", sizeof(out->device));
        else if (has_exec) rosie_strlcpy(out->device, "Local", sizeof(out->device));
    }
    return out->ready;
}

void rosie_tts_set_engine(RosieTts *tts, const char *engine_name) {
    if (!tts) return;
    tts_mutex_lock(&tts->mu);
    rosie_strlcpy(tts->engine, (engine_name && *engine_name) ? engine_name : "supertonic3", sizeof(tts->engine));
    tts_mutex_unlock(&tts->mu);
}

static void resolve_default_dir(const char *override_dir, char *out, size_t cap) {
    if (override_dir && *override_dir) {
        rosie_strlcpy(out, override_dir, cap);
        return;
    }
    const char *env = getenv("ROSIE_TTS_MODEL_DIR");
    if (env && *env) {
        rosie_strlcpy(out, env, cap);
        return;
    }
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(out, cap, "%s/.local/share/rosie/models/tts/supertonic3", home);
    } else {
        out[0] = '\0';
    }
}

bool rosie_tts_models_installed(const char *model_dir) {
    char dir[512];
    resolve_default_dir(model_dir, dir, sizeof(dir));
    if (!dir[0]) return false;
    static const char *const k_req[] = {
        "onnx/duration_predictor.onnx",
        "onnx/text_encoder.onnx",
        "onnx/vector_estimator.onnx",
        "onnx/vocoder.onnx",
        "onnx/unicode_indexer.json",
    };
    char p[640];
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(k_req); i++) {
        snprintf(p, sizeof(p), "%s/%s", dir, k_req[i]);
        if (!rosie_fs_exists(p)) return false;
    }
    return true;
}

#ifdef ROSIE_HAS_ONNX
/* Locale-independent ASCII float parser (immune to tr_TR.UTF-8 comma decimal!). */
static bool parse_ascii_float(const char *s, const char **end_out, float *val_out) {
    while (*s && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == '[' || *s == ']' || *s == ',')) s++;
    if (!*s) return false;
    double sign = 1.0;
    if (*s == '-') { sign = -1.0; s++; }
    else if (*s == '+') { s++; }
    bool any = false;
    double v = 0.0;
    while (*s >= '0' && *s <= '9') { v = v * 10.0 + (double)(*s - '0'); s++; any = true; }
    if (*s == '.') {
        s++;
        double frac = 0.1;
        while (*s >= '0' && *s <= '9') { v += (double)(*s - '0') * frac; frac *= 0.1; s++; any = true; }
    }
    if (!any) return false;
    if (*s == 'e' || *s == 'E') {
        s++;
        int esign = 1, expv = 0;
        if (*s == '-') { esign = -1; s++; }
        else if (*s == '+') { s++; }
        while (*s >= '0' && *s <= '9') { expv = expv * 10 + (*s - '0'); s++; }
        v *= pow(10.0, (double)(esign * expv));
    }
    *val_out = (float)(v * sign);
    if (end_out) *end_out = s;
    return true;
}

static bool load_indexer_json(const char *path, int32_t **out_arr) {
    size_t len = 0u;
    char *raw = rosie_fs_read_file(path, &len);
    if (!raw) return false;
    int32_t *arr = (int32_t *)malloc(TTS_INDEXER_SIZE * sizeof(int32_t));
    if (!arr) { free(raw); return false; }
    for (size_t i = 0; i < TTS_INDEXER_SIZE; i++) arr[i] = -1;

    const char *p = strchr(raw, '[');
    size_t idx = 0u;
    if (p) p++;
    while (p && *p && idx < TTS_INDEXER_SIZE) {
        while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',')) p++;
        if (*p == ']' || !*p) break;
        char *endp = NULL;
        long v = strtol(p, &endp, 10);
        if (!endp || endp == p) break;
        arr[idx++] = (int32_t)v;
        p = endp;
    }
    free(raw);
    if (idx < 128u) { free(arr); return false; }
    *out_arr = arr;
    return true;
}

static bool extract_json_float_block(const char *raw, const char *key, float *dst, size_t count) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *k = strstr(raw, pat);
    if (!k) return false;
    const char *data = strstr(k, "\"data\"");
    if (!data) return false;
    const char *p = strchr(data, '[');
    if (!p) return false;
    size_t n = 0u;
    while (*p && n < count) {
        float f = 0.0f;
        const char *next = NULL;
        if (!parse_ascii_float(p, &next, &f)) break;
        dst[n++] = f;
        p = next;
    }
    return n == count;
}
#endif /* ROSIE_HAS_ONNX */

/* ---------- Pure-C17 UTF-8 + NFKD Text Preprocessor (EN + TR + 29 langs) ---------- */

static uint32_t utf8_next(const char **pp) {
    const unsigned char *s = (const unsigned char *)*pp;
    if (!s || !*s) return 0u;
    uint32_t cp = 0u;
    if (s[0] < 0x80u) {
        cp = s[0]; *pp += 1;
    } else if ((s[0] & 0xE0u) == 0xC0u && s[1]) {
        cp = ((uint32_t)(s[0] & 0x1Fu) << 6) | (uint32_t)(s[1] & 0x3Fu); *pp += 2;
    } else if ((s[0] & 0xF0u) == 0xE0u && s[1] && s[2]) {
        cp = ((uint32_t)(s[0] & 0x0Fu) << 12) | ((uint32_t)(s[1] & 0x3Fu) << 6) | (uint32_t)(s[2] & 0x3Fu); *pp += 3;
    } else if ((s[0] & 0xF8u) == 0xF0u && s[1] && s[2] && s[3]) {
        cp = ((uint32_t)(s[0] & 0x07u) << 18) | ((uint32_t)(s[1] & 0x3Fu) << 12) |
             ((uint32_t)(s[2] & 0x3Fu) << 6) | (uint32_t)(s[3] & 0x3Fu); *pp += 4;
    } else {
        cp = s[0]; *pp += 1;
    }
    return cp;
}

/* Decompose common Latin/Turkish precomposed letters into NFD `(base, combining_mark)`. */
static size_t decompose_nfkd_cp(uint32_t cp, uint16_t out[2]) {
    switch (cp) {
        /* Turkish */
        case 0x00E7u: out[0] = 'c'; out[1] = 0x0327u; return 2u; /* ç */
        case 0x00C7u: out[0] = 'C'; out[1] = 0x0327u; return 2u; /* Ç */
        case 0x011Fu: out[0] = 'g'; out[1] = 0x0306u; return 2u; /* ğ */
        case 0x011Eu: out[0] = 'G'; out[1] = 0x0306u; return 2u; /* Ğ */
        case 0x0130u: out[0] = 'I'; out[1] = 0x0307u; return 2u; /* İ */
        case 0x00F6u: out[0] = 'o'; out[1] = 0x0308u; return 2u; /* ö */
        case 0x00D6u: out[0] = 'O'; out[1] = 0x0308u; return 2u; /* Ö */
        case 0x015Fu: out[0] = 's'; out[1] = 0x0327u; return 2u; /* ş */
        case 0x015Eu: out[0] = 'S'; out[1] = 0x0327u; return 2u; /* Ş */
        case 0x00FCu: out[0] = 'u'; out[1] = 0x0308u; return 2u; /* ü */
        case 0x00DCu: out[0] = 'U'; out[1] = 0x0308u; return 2u; /* Ü */
        /* Common European accents */
        case 0x00E1u: out[0] = 'a'; out[1] = 0x0301u; return 2u; /* á */
        case 0x00E9u: out[0] = 'e'; out[1] = 0x0301u; return 2u; /* é */
        case 0x00EDu: out[0] = 'i'; out[1] = 0x0301u; return 2u; /* í */
        case 0x00F3u: out[0] = 'o'; out[1] = 0x0301u; return 2u; /* ó */
        case 0x00FAu: out[0] = 'u'; out[1] = 0x0301u; return 2u; /* ú */
        case 0x00F1u: out[0] = 'n'; out[1] = 0x0303u; return 2u; /* ñ */
        case 0x00E4u: out[0] = 'a'; out[1] = 0x0308u; return 2u; /* ä */
        /* Smart quotes & dashes */
        case 0x2013u: case 0x2014u: case 0x2011u: out[0] = '-'; return 1u;
        case 0x201Cu: case 0x201Du: out[0] = '"'; return 1u;
        case 0x2018u: case 0x2019u: case 0x00B4u: out[0] = '\''; return 1u;
        case '_': case '[': case ']': case '|': case '/': case '#': case 0x2192u: case 0x2190u:
            out[0] = ' '; return 1u;
        default: break;
    }
    /* Drop emojis & high SMP symbols */
    if (cp >= 0x1F000u || (cp >= 0x2600u && cp <= 0x27BFu) || cp > 0xFFFFu) return 0u;
    if (cp == 0x2665u || cp == 0x2606u || cp == 0x2661u || cp == 0x00A9u || cp == '\\') return 0u;
    out[0] = (uint16_t)cp;
    return 1u;
}

const char *rosie_tts_detect_lang(const char *text, const char *fallback_lang) {
    if (text) {
        const char *p = text;
        while (*p) {
            uint32_t cp = utf8_next(&p);
            if (cp == 0x011Fu || cp == 0x011Eu || /* ğ Ğ */
                cp == 0x0131u || cp == 0x0130u || /* ı İ */
                cp == 0x015Fu || cp == 0x015Eu) { /* ş Ş */
                return "tr";
            }
        }
    }
    if (fallback_lang && strlen(fallback_lang) == 2u) return fallback_lang;
    return "en";
}

/* Match ASCII case-insensitive token at `p` followed by a non-letter word boundary. */
static bool match_ci_word(const char *p, const char *tok, size_t *tok_len_out) {
    size_t tl = strlen(tok);
    for (size_t i = 0u; i < tl; i++) {
        unsigned char a = (unsigned char)p[i];
        unsigned char b = (unsigned char)tok[i];
        if (!a) return false;
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + ('a' - 'A'));
        if (a != b) return false;
    }
    unsigned char nxt = (unsigned char)p[tl];
    if ((nxt >= 'a' && nxt <= 'z') || (nxt >= 'A' && nxt <= 'Z') || nxt >= 0x80u) return false;
    if (tok_len_out) *tok_len_out = tl;
    return true;
}

static bool str_buf_ends_with_digit(const RosieStr *s) {
    if (!s || !s->data || s->len == 0u) return false;
    return isdigit((unsigned char)s->data[s->len - 1u]) != 0;
}

static void str_buf_append_spaced(RosieStr *s, const char *word) {
    if (!s || !word || !*word) return;
    if (s->len > 0u && s->data[s->len - 1u] != ' ' && s->data[s->len - 1u] != '(') {
        rosie_str_append_char(s, ' ');
    }
    rosie_str_append(s, word);
}

void rosie_tts_normalize_spoken(const char *utf8_in, const char *lang,
                                char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return;
    out[0] = '\0';
    if (!utf8_in || !*utf8_in) return;

    bool is_tr = (lang && rosie_str_ieq(lang, "tr"));

    static const struct {
        const char *unit;
        const char *en;
        const char *tr;
    } kUnits[] = {
        { "mcg", "micrograms",  "mikrogram"  },
        { "ghz", "gigahertz",   "gigahertz"  },
        { "mhz", "megahertz",   "megahertz"  },
        { "khz", "kilohertz",   "kilohertz"  },
        { "mg",  "milligrams",  "miligram"   },
        { "kg",  "kilograms",   "kilogram"   },
        { "ml",  "milliliters", "mililitre"  },
        { "km",  "kilometers",  "kilometre"  },
        { "cm",  "centimeters", "santimetre" },
        { "mm",  "millimeters", "milimetre"  },
        { "ms",  "milliseconds","milisaniye" },
        { "tb",  "terabytes",   "terabayt"   },
        { "gb",  "gigabytes",   "gigabayt"   },
        { "mb",  "megabytes",   "megabayt"   },
        { "kb",  "kilobytes",   "kilobayt"   },
    };

    RosieStr s;
    rosie_str_init(&s, strlen(utf8_in) + 128u);

    const char *p = utf8_in;
    while (*p) {
        /* 1) Leading percentage (`%50` or `% 50`): TR -> "yüzde 50", EN -> "50 percent" */
        if (*p == '%') {
            const char *q = p + 1;
            if (*q == ' ') q++;
            if (isdigit((unsigned char)*q)) {
                const char *ns = q;
                while (isdigit((unsigned char)*q) ||
                       ((*q == '.' || *q == ',') && isdigit((unsigned char)q[1]))) {
                    q++;
                }
                if (is_tr) {
                    str_buf_append_spaced(&s, "yüzde ");
                    for (const char *np = ns; np < q; np++) rosie_str_append_char(&s, *np);
                } else {
                    if (s.len > 0u && s.data[s.len - 1u] != ' ') rosie_str_append_char(&s, ' ');
                    for (const char *np = ns; np < q; np++) rosie_str_append_char(&s, *np);
                    rosie_str_append(&s, " percent");
                }
                p = q;
                continue;
            }
            /* Trailing percentage (`50%`, `99.5%`): TR rewrites preceding number -> "yüzde 50" */
            if (str_buf_ends_with_digit(&s)) {
                if (is_tr) {
                    size_t num_start = s.len;
                    while (num_start > 0u) {
                        char ch = s.data[num_start - 1u];
                        if (isdigit((unsigned char)ch) ||
                            ((ch == '.' || ch == ',') && num_start >= 2u &&
                             isdigit((unsigned char)s.data[num_start - 2u]))) {
                            num_start--;
                        } else {
                            break;
                        }
                    }
                    char num_tmp[64];
                    size_t nlen = s.len - num_start;
                    if (nlen > 0u && nlen < sizeof(num_tmp)) {
                        memcpy(num_tmp, s.data + num_start, nlen);
                        num_tmp[nlen] = '\0';
                        s.len = num_start;
                        s.data[s.len] = '\0';
                        str_buf_append_spaced(&s, "yüzde ");
                        rosie_str_append(&s, num_tmp);
                    } else {
                        str_buf_append_spaced(&s, "yüzde");
                    }
                } else {
                    str_buf_append_spaced(&s, "percent");
                }
                p++;
                continue;
            }
        }

        /* 2) Degree units (`°C` / `°F`, UTF-8 C2 B0) after a digit */
        if ((unsigned char)p[0] == 0xC2u && (unsigned char)p[1] == 0xB0u && str_buf_ends_with_digit(&s)) {
            if (p[2] == 'C' || p[2] == 'c') {
                str_buf_append_spaced(&s, is_tr ? "derece" : "degrees Celsius");
                p += 3;
                continue;
            }
            if (p[2] == 'F' || p[2] == 'f') {
                str_buf_append_spaced(&s, is_tr ? "fahrenhayt" : "degrees Fahrenheit");
                p += 3;
                continue;
            }
        }

        /* 3) Microgram symbol (`µg` C2 B5 'g' or `μg` CE BC 'g') after a digit */
        if ((((unsigned char)p[0] == 0xC2u && (unsigned char)p[1] == 0xB5u) ||
             ((unsigned char)p[0] == 0xCEu && (unsigned char)p[1] == 0xBCu)) &&
            (p[2] == 'g' || p[2] == 'G') && str_buf_ends_with_digit(&s)) {
            str_buf_append_spaced(&s, is_tr ? "mikrogram" : "micrograms");
            p += 3;
            continue;
        }

        /* 4) Numeric range (`3-4`, `80–100`, `5—6`): digit + dash + digit -> "to" (EN) / "ila" (TR) */
        if (str_buf_ends_with_digit(&s)) {
            size_t dash_len = 0u;
            if (*p == '-') {
                dash_len = 1u;
            } else if ((unsigned char)p[0] == 0xE2u && (unsigned char)p[1] == 0x80u &&
                       ((unsigned char)p[2] == 0x93u || (unsigned char)p[2] == 0x94u)) {
                dash_len = 3u;
            }
            if (dash_len > 0u && isdigit((unsigned char)p[dash_len])) {
                rosie_str_append(&s, is_tr ? " ila " : " to ");
                p += dash_len;
                continue;
            }
        }

        /* 5) Metric / digital units glued to or following a digit (`400mg`, `16 GB`, `500ms`) */
        {
            bool after_digit = str_buf_ends_with_digit(&s);
            const char *uptr = p;
            if (after_digit && *uptr == ' ' && isalpha((unsigned char)uptr[1])) {
                uptr++;
            }
            if (after_digit && isalpha((unsigned char)*uptr)) {
                bool matched_u = false;
                for (size_t ui = 0u; ui < ROSIE_ARRAY_LEN(kUnits); ui++) {
                    size_t ulen = 0u;
                    if (match_ci_word(uptr, kUnits[ui].unit, &ulen)) {
                        str_buf_append_spaced(&s, is_tr ? kUnits[ui].tr : kUnits[ui].en);
                        p = uptr + ulen;
                        matched_u = true;
                        break;
                    }
                }
                if (matched_u) continue;
            }
        }

        /* 6) Spoken connectors & common abbreviations */
        if (*p == '&') {
            str_buf_append_spaced(&s, is_tr ? "ve" : "and");
            rosie_str_append_char(&s, ' ');
            p++;
            while (*p == ' ') p++;
            continue;
        }
        bool at_word_start = (s.len == 0u || isspace((unsigned char)s.data[s.len - 1u]) ||
                              s.data[s.len - 1u] == ',' || s.data[s.len - 1u] == '(');
        if (at_word_start) {
            size_t alen = 0u;
            if (match_ci_word(p, "e.g.", &alen)) {
                rosie_str_append(&s, is_tr ? "örneğin" : "for example");
                p += alen;
                continue;
            }
            if (match_ci_word(p, "i.e.", &alen)) {
                rosie_str_append(&s, is_tr ? "yani" : "that is");
                p += alen;
                continue;
            }
            if (match_ci_word(p, "vs.", &alen) || match_ci_word(p, "vs", &alen)) {
                rosie_str_append(&s, is_tr ? "karşı" : "versus");
                p += alen;
                continue;
            }
        }

        /* 7) Slash between words/numbers (not URLs like "https://") -> soft pause ", " */
        if (*p == '/' && s.len > 0u && s.data[s.len - 1u] != ':' && p[1] != '/' &&
            isalnum((unsigned char)s.data[s.len - 1u]) && isalnum((unsigned char)p[1])) {
            rosie_str_append(&s, ", ");
            p++;
            continue;
        }

        /* 8) Parentheses -> soft natural spoken comma pause instead of clipped prosody */
        if (*p == '(') {
            if (s.len > 0u && s.data[s.len - 1u] != ' ' && s.data[s.len - 1u] != ',') {
                rosie_str_append(&s, ", ");
            } else if (s.len > 1u && s.data[s.len - 1u] == ' ' && s.data[s.len - 2u] != ',') {
                s.data[s.len - 1u] = ',';
                rosie_str_append_char(&s, ' ');
            }
            p++;
            continue;
        }
        if (*p == ')') {
            if (p[1] && p[1] != '.' && p[1] != ',' && p[1] != '!' && p[1] != '?' && p[1] != ';') {
                rosie_str_append(&s, ", ");
            }
            p++;
            continue;
        }

        /* Collapse duplicate spaces cleanly */
        if (*p == ' ' && s.len > 0u && s.data[s.len - 1u] == ' ') {
            p++;
            continue;
        }
        rosie_str_append_char(&s, *p);
        p++;
    }

    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    rosie_str_trim_inplace(out);
    rosie_str_clear(&s);
}

size_t rosie_tts_preprocess_nfkd(const char *utf8_in, const char *lang,
                                 uint16_t *codepoints_out, size_t max_cp) {
    if (!utf8_in || !codepoints_out || max_cp < 16u) return 0u;
    const char *lg = (lang && strlen(lang) == 2u) ? lang : "en";

    /* Prefix: <lang> */
    size_t n = 0u;
    codepoints_out[n++] = '<';
    codepoints_out[n++] = (uint16_t)lg[0];
    codepoints_out[n++] = (uint16_t)lg[1];
    codepoints_out[n++] = '>';

    size_t body_start = n;
    bool prev_space = true;
    const char *p = utf8_in;
    while (*p && n + 10u < max_cp) {
        uint32_t cp = utf8_next(&p);
        if (cp == '\n' || cp == '\r' || cp == '\t') cp = ' ';
        uint16_t dec[2];
        size_t nd = decompose_nfkd_cp(cp, dec);
        for (size_t i = 0; i < nd && n + 10u < max_cp; i++) {
            uint16_t c = dec[i];
            if (c == ' ') {
                if (prev_space) continue;
                prev_space = true;
                codepoints_out[n++] = ' ';
            } else {
                prev_space = false;
                codepoints_out[n++] = c;
            }
        }
    }
    while (n > body_start && codepoints_out[n - 1u] == ' ') n--;
    if (n == body_start) return 0u;

    /* Ensure trailing sentence punctuation (Supertonic requirement for clean prosody!) */
    uint16_t last = codepoints_out[n - 1u];
    if (last != '.' && last != '!' && last != '?' && last != ';' && last != ':' &&
        last != ',' && last != '"' && last != '\'') {
        codepoints_out[n++] = '.';
    }

    /* Suffix: </lang> */
    codepoints_out[n++] = '<';
    codepoints_out[n++] = '/';
    codepoints_out[n++] = (uint16_t)lg[0];
    codepoints_out[n++] = (uint16_t)lg[1];
    codepoints_out[n++] = '>';
    return n;
}

#ifdef ROSIE_HAS_ONNX

static void tts_release_st(const OrtApi *api, OrtStatus *st) {
    if (st && api) api->ReleaseStatus(st);
}

static float rng_normal(uint64_t *state) {
    /* Deterministic xorshift64* + Box-Muller transform -> N(0, 1) */
    uint64_t s1 = *state;
    s1 ^= s1 >> 12; s1 ^= s1 << 25; s1 ^= s1 >> 27;
    uint64_t r1 = s1 * 0x2545F4914F6CDD1DULL;
    s1 ^= s1 >> 12; s1 ^= s1 << 25; s1 ^= s1 >> 27;
    uint64_t r2 = s1 * 0x2545F4914F6CDD1DULL;
    *state = s1;

    double u1 = ((double)(r1 >> 11) + 1.0) / 9007199254740993.0;
    double u2 = ((double)(r2 >> 11)) / 9007199254740992.0;
    return (float)(sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2));
}

static bool load_voice_style_locked(RosieTts *t, const char *voice_name) {
    const char *v = (voice_name && *voice_name) ? voice_name : "F1";
    if (t->style_ttl && t->style_dp && strcmp(t->loaded_voice, v) == 0) return true;

    char path[640];
    snprintf(path, sizeof(path), "%s/voice_styles/%s.json", t->model_dir, v);
    if (!rosie_fs_exists(path)) {
        snprintf(path, sizeof(path), "%s/voice_styles/F1.json", t->model_dir);
        v = "F1";
    }
    size_t len = 0u;
    char *raw = rosie_fs_read_file(path, &len);
    if (!raw) return false;

    if (!t->style_ttl) t->style_ttl = (float *)malloc(TTS_STYLE_TTL_LEN * sizeof(float));
    if (!t->style_dp)  t->style_dp  = (float *)malloc(TTS_STYLE_DP_LEN * sizeof(float));
    bool ok = t->style_ttl && t->style_dp &&
              extract_json_float_block(raw, "style_ttl", t->style_ttl, TTS_STYLE_TTL_LEN) &&
              extract_json_float_block(raw, "style_dp",  t->style_dp,  TTS_STYLE_DP_LEN);
    free(raw);
    if (ok) rosie_strlcpy(t->loaded_voice, v, sizeof(t->loaded_voice));
    return ok;
}

static bool ensure_loaded_locked(RosieTts *t, const char *voice_name) {
    if (t->loaded) return load_voice_style_locked(t, voice_name);
    if (t->load_failed) return false;
    if (!rosie_tts_models_installed(t->model_dir)) {
        t->load_failed = true;
        return false;
    }

    char p_idx[640], p_dp[640], p_enc[640], p_vec[640], p_voc[640];
    snprintf(p_idx, sizeof(p_idx), "%s/onnx/unicode_indexer.json", t->model_dir);
    snprintf(p_dp,  sizeof(p_dp),  "%s/onnx/duration_predictor.onnx", t->model_dir);
    snprintf(p_enc, sizeof(p_enc), "%s/onnx/text_encoder.onnx", t->model_dir);
    snprintf(p_vec, sizeof(p_vec), "%s/onnx/vector_estimator.onnx", t->model_dir);
    snprintf(p_voc, sizeof(p_voc), "%s/onnx/vocoder.onnx", t->model_dir);

    if (!load_indexer_json(p_idx, &t->indexer)) {
        t->load_failed = true;
        return false;
    }

    t->api = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    if (!t->api ||
        t->api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "rosie-tts", &t->env) != NULL ||
        t->api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &t->mem_info) != NULL) {
        t->load_failed = true;
        return false;
    }

    OrtSessionOptions *opts = NULL;
    if (t->api->CreateSessionOptions(&opts) != NULL || !opts) {
        t->load_failed = true;
        return false;
    }
    int n_threads = rosie_onnx_configure_session(t->api, opts, ROSIE_ONNX_PROFILE_INTERACTIVE);

    OrtStatus *s1 = t->api->CreateSession(t->env, p_dp,  opts, &t->dp_sess);
    OrtStatus *s2 = t->api->CreateSession(t->env, p_enc, opts, &t->enc_sess);
    OrtStatus *s3 = t->api->CreateSession(t->env, p_vec, opts, &t->vec_sess);
    OrtStatus *s4 = t->api->CreateSession(t->env, p_voc, opts, &t->voc_sess);
    tts_release_st(t->api, s1); tts_release_st(t->api, s2);
    tts_release_st(t->api, s3); tts_release_st(t->api, s4);
    t->api->ReleaseSessionOptions(opts);

    if (!t->dp_sess || !t->enc_sess || !t->vec_sess || !t->voc_sess || !load_voice_style_locked(t, voice_name)) {
        t->load_failed = true;
        return false;
    }

    t->loaded = true;
    atomic_store(&t->last_used_us, rosie_time_monotonic_us());
    fprintf(stderr, "rosie-tts: Supertonic-3 ONNX ready (voice=%s, threads=%d, 44.1 kHz, 0 MB VRAM)\n",
            t->loaded_voice, n_threads);
    fflush(stderr);
    return true;
}

static bool synthesize_chunk_locked(RosieTts *t, const char *chunk, const char *lang,
                                    float speed, int total_steps, float volume,
                                    bool respect_stop_req,
                                    float **pcm_out, size_t *n_out) {
    uint16_t cps[512];
    size_t n_cp = rosie_tts_preprocess_nfkd(chunk, lang, cps, 512u);
    if (n_cp == 0u) return false;

    int64_t *text_ids = (int64_t *)calloc(n_cp, sizeof(int64_t));
    float   *text_mask = (float *)malloc(n_cp * sizeof(float));
    if (!text_ids || !text_mask) { free(text_ids); free(text_mask); return false; }

    size_t L = 0u;
    for (size_t i = 0; i < n_cp; i++) {
        int32_t tid = t->indexer[cps[i]];
        if (tid >= 0) {
            text_ids[L] = (int64_t)tid;
            text_mask[L] = 1.0f;
            L++;
        }
    }
    if (L == 0u) { free(text_ids); free(text_mask); return false; }

    const OrtApi *api = t->api;
    int64_t ids_dims[2]   = { 1, (int64_t)L };
    int64_t tmask_dims[3] = { 1, 1, (int64_t)L };
    int64_t dp_dims[3]    = { 1, 8, 16 };
    int64_t ttl_dims[3]   = { 1, 50, 256 };

    OrtValue *v_ids = NULL, *v_tmask = NULL, *v_sdp = NULL, *v_sttl = NULL;
    OrtStatus *st = NULL;
    bool ok = false;
    OrtValue *v_dur = NULL, *v_temb = NULL, *v_lat = NULL, *v_wav = NULL;
    float *xt = NULL, *lmask = NULL;

    st = api->CreateTensorWithDataAsOrtValue(t->mem_info, text_ids, L * sizeof(int64_t), ids_dims, 2u, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &v_ids);
    if (st) goto cleanup;
    st = api->CreateTensorWithDataAsOrtValue(t->mem_info, text_mask, L * sizeof(float), tmask_dims, 3u, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &v_tmask);
    if (st) goto cleanup;
    st = api->CreateTensorWithDataAsOrtValue(t->mem_info, t->style_dp, TTS_STYLE_DP_LEN * sizeof(float), dp_dims, 3u, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &v_sdp);
    if (st) goto cleanup;
    st = api->CreateTensorWithDataAsOrtValue(t->mem_info, t->style_ttl, TTS_STYLE_TTL_LEN * sizeof(float), ttl_dims, 3u, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &v_sttl);
    if (st) goto cleanup;

    /* 1) Duration Predictor */
    {
        const char *in_n[3] = { "text_ids", "style_dp", "text_mask" };
        const OrtValue *in_v[3] = { v_ids, v_sdp, v_tmask };
        const char *out_n[1] = { "duration" };
        st = api->Run(t->dp_sess, NULL, in_n, in_v, 3u, out_n, 1u, &v_dur);
        if (st || !v_dur) goto cleanup;
    }
    float *dur_ptr = NULL;
    st = api->GetTensorMutableData(v_dur, (void **)&dur_ptr);
    if (st || !dur_ptr) goto cleanup;
    float spd = (speed >= 0.6f && speed <= 1.8f) ? speed : 1.08f;
    float dur_sec = dur_ptr[0] / spd;
    /* PV-20: guard against NaN/Inf from model output before casting to size_t! */
    if (!isfinite(dur_sec) || dur_sec < 0.15f) dur_sec = 0.15f;
    if (dur_sec > 25.0f) dur_sec = 25.0f;

    /* 2) Text Encoder */
    {
        const char *in_n[3] = { "text_ids", "style_ttl", "text_mask" };
        const OrtValue *in_v[3] = { v_ids, v_sttl, v_tmask };
        const char *out_n[1] = { "text_emb" };
        st = api->Run(t->enc_sess, NULL, in_n, in_v, 3u, out_n, 1u, &v_temb);
        if (st || !v_temb) goto cleanup;
    }

    /* 3) Flow-Matching Vector Estimator (total_steps = 5) */
    size_t target_wav = (size_t)(dur_sec * (float)ROSIE_TTS_SAMPLE_RATE);
    int64_t lat_len = (int64_t)((target_wav + (size_t)TTS_CHUNK_SIZE - 1u) / (size_t)TTS_CHUNK_SIZE);
    if (lat_len < 1) lat_len = 1;
    size_t lat_elems = (size_t)TTS_LATENT_DIM * (size_t)lat_len;
    xt    = (float *)malloc(lat_elems * sizeof(float));
    lmask = (float *)malloc((size_t)lat_len * sizeof(float));
    if (!xt || !lmask) goto cleanup;

    for (size_t i = 0; i < lat_elems; i++) xt[i] = rng_normal(&t->rng_state);
    for (int64_t i = 0; i < lat_len; i++) lmask[i] = 1.0f;

    int64_t lat_dims[3]   = { 1, TTS_LATENT_DIM, lat_len };
    int64_t lmask_dims[3] = { 1, 1, lat_len };
    int64_t step_dims[1]  = { 1 };
    int steps = (total_steps >= 2 && total_steps <= 12) ? total_steps : 5;
    float f_total = (float)steps;

    OrtValue *v_lmask = NULL, *v_tot = NULL;
    st = api->CreateTensorWithDataAsOrtValue(t->mem_info, lmask, (size_t)lat_len * sizeof(float), lmask_dims, 3u, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &v_lmask);
    if (st) goto cleanup;
    st = api->CreateTensorWithDataAsOrtValue(t->mem_info, &f_total, sizeof(float), step_dims, 1u, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &v_tot);
    if (st) { api->ReleaseValue(v_lmask); goto cleanup; }

    /* Zero-copy latent handoff across flow-matching steps directly into the vocoder */
    st = api->CreateTensorWithDataAsOrtValue(t->mem_info, xt, lat_elems * sizeof(float), lat_dims, 3u, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &v_lat);
    if (st) {
        api->ReleaseValue(v_lmask);
        api->ReleaseValue(v_tot);
        goto cleanup;
    }

    for (int s = 0; s < steps; s++) {
        if (respect_stop_req && atomic_load(&t->stop_req)) {
            api->ReleaseValue(v_lmask);
            api->ReleaseValue(v_tot);
            goto cleanup;
        }
        float f_cur = (float)s;
        OrtValue *v_cur = NULL, *v_out = NULL;
        st = api->CreateTensorWithDataAsOrtValue(t->mem_info, &f_cur, sizeof(float), step_dims, 1u, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &v_cur);
        if (!st) {
            const char *in_n[7] = { "noisy_latent", "text_emb", "style_ttl", "latent_mask", "text_mask", "current_step", "total_step" };
            const OrtValue *in_v[7] = { v_lat, v_temb, v_sttl, v_lmask, v_tmask, v_cur, v_tot };
            const char *out_n[1] = { "denoised_latent" };
            st = api->Run(t->vec_sess, NULL, in_n, in_v, 7u, out_n, 1u, &v_out);
        }
        if (v_cur) api->ReleaseValue(v_cur);
        if (st || !v_out) {
            if (v_out) api->ReleaseValue(v_out);
            api->ReleaseValue(v_lmask);
            api->ReleaseValue(v_tot);
            goto cleanup;
        }
        api->ReleaseValue(v_lat);
        v_lat = v_out;
    }
    api->ReleaseValue(v_lmask);
    api->ReleaseValue(v_tot);

    /* 4) Studio 44.1 kHz Vocoder (consumes final v_lat directly with zero copy) */
    {
        const char *in_n[1]  = { "latent" };
        const char *out_n[1] = { "wav_tts" };
        st = api->Run(t->voc_sess, NULL, in_n, (const OrtValue *const *)&v_lat, 1u, out_n, 1u, &v_wav);
        if (st || !v_wav) goto cleanup;
    }

    OrtTensorTypeAndShapeInfo *winfo = NULL;
    if (api->GetTensorTypeAndShape(v_wav, &winfo) == NULL && winfo) {
        size_t total_wav = 0u;
        float *wptr = NULL;
        if (api->GetTensorShapeElementCount(winfo, &total_wav) == NULL &&
            api->GetTensorMutableData(v_wav, (void **)&wptr) == NULL && wptr && total_wav > 0u) {
            /* Keep the full vocoder release tail (never clip the final syllable!) + 40 ms clean pad */
            size_t take = total_wav;
            size_t pad  = (size_t)(ROSIE_TTS_SAMPLE_RATE / 25); /* 40 ms clean silence pad */
            float *out_pcm = (float *)calloc(take + pad, sizeof(float));
            if (out_pcm) {
                float gain = (volume >= 0.05f && volume <= 1.2f) ? volume : 0.85f;
                for (size_t i = 0; i < take; i++) {
                    float s = wptr[i] * gain;
                    if (s > 0.98f) s = 0.98f;
                    if (s < -0.98f) s = -0.98f;
                    out_pcm[i] = s;
                }
                /* Gentle 5 ms fade-out on the last 220 samples to eliminate end clicks */
                size_t fade = take < 220u ? take : 220u;
                for (size_t i = 0; i < fade; i++) {
                    out_pcm[take - fade + i] *= (float)(fade - i) / (float)fade;
                }
                *pcm_out = out_pcm;
                *n_out   = take + pad;
                ok = true;
            }
        }
        api->ReleaseTensorTypeAndShapeInfo(winfo);
    }

cleanup:
    if (st) tts_release_st(api, st);
    if (v_wav)   api->ReleaseValue(v_wav);
    if (v_lat)   api->ReleaseValue(v_lat);
    if (v_temb)  api->ReleaseValue(v_temb);
    if (v_dur)   api->ReleaseValue(v_dur);
    if (v_sttl)  api->ReleaseValue(v_sttl);
    if (v_sdp)   api->ReleaseValue(v_sdp);
    if (v_tmask) api->ReleaseValue(v_tmask);
    if (v_ids)   api->ReleaseValue(v_ids);
    free(xt);
    free(lmask);
    free(text_ids);
    free(text_mask);
    return ok;
}

#endif /* ROSIE_HAS_ONNX */

#ifndef _WIN32
static void tts_child_close_fds(int min_fd) {
#if defined(__linux__) && defined(SYS_close_range)
    if (syscall(SYS_close_range, (unsigned int)min_fd, ~0u, 0u) == 0) return;
#endif
    long max_fd = sysconf(_SC_OPEN_MAX);
    if (max_fd < 0 || max_fd > 4096) max_fd = 4096;
    for (int fd = min_fd; fd < (int)max_fd; fd++) {
        (void)close(fd);
    }
}

static void tts_terminate_and_reap(pid_t pid, int *status_out) {
    int st = 0;
    (void)kill(pid, SIGTERM);
    int64_t deadline = rosie_time_monotonic_us() + 500000LL;
    for (;;) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            if (status_out) *status_out = st;
            return;
        }
        if (r < 0) {
            if (errno == EINTR) continue;
            if (status_out) *status_out = st;
            return;
        }
        if (rosie_time_monotonic_us() >= deadline) {
            (void)kill(pid, SIGKILL);
            break;
        }
        rosie_sleep_ms(10);
    }
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (status_out) *status_out = st;
}

/* Portable WAV loader (PCM16 or IEEE Float32, mono/stereo, any sample rate -> 44100 Hz float32 mono). */
static uint16_t rd_u16_le(const uint8_t *p) { return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool load_wav_resampled_44k(const char *path, float volume, float **pcm_out, size_t *n_out) {
    if (!path || !pcm_out || !n_out) return false;
    size_t flen = 0u;
    char *raw = rosie_fs_read_file(path, &flen);
    if (!raw || flen < 44u) { free(raw); return false; }
    const uint8_t *b = (const uint8_t *)raw;
    if (memcmp(b, "RIFF", 4) != 0 || memcmp(b + 8, "WAVE", 4) != 0) { free(raw); return false; }

    uint16_t fmt = 0u, channels = 0u, bits = 0u;
    uint32_t sr = 0u;
    const uint8_t *data_ptr = NULL;
    uint32_t data_sz = 0u;

    size_t pos = 12u;
    while (pos + 8u <= flen) {
        uint32_t csz = rd_u32_le(b + pos + 4u);
        if (pos + 8u + csz > flen) csz = (uint32_t)(flen - (pos + 8u));
        if (memcmp(b + pos, "fmt ", 4) == 0 && csz >= 16u) {
            fmt      = rd_u16_le(b + pos + 8u);
            channels = rd_u16_le(b + pos + 10u);
            sr       = rd_u32_le(b + pos + 12u);
            bits     = rd_u16_le(b + pos + 22u);
        } else if (memcmp(b + pos, "data", 4) == 0) {
            data_ptr = b + pos + 8u;
            data_sz  = csz;
        }
        pos += 8u + csz + (csz & 1u);
    }

    if (!data_ptr || data_sz == 0u || sr < 8000u || sr > 192000u || channels < 1u || channels > 2u) {
        free(raw);
        return false;
    }

    size_t bps = (size_t)(bits / 8u);
    if (!((fmt == 1u && bits == 16u) || (fmt == 3u && bits == 32u))) {
        free(raw);
        return false;
    }
    size_t n_frames = (size_t)data_sz / (bps * (size_t)channels);
    if (n_frames == 0u) { free(raw); return false; }

    float *mono = (float *)malloc(n_frames * sizeof(float));
    if (!mono) { free(raw); return false; }

    for (size_t i = 0u; i < n_frames; i++) {
        float acc = 0.0f;
        for (uint16_t c = 0u; c < channels; c++) {
            const uint8_t *sp = data_ptr + (i * (size_t)channels + (size_t)c) * bps;
            if (fmt == 1u) {
                int16_t s16 = (int16_t)rd_u16_le(sp);
                acc += (float)s16 / 32768.0f;
            } else {
                float f32 = 0.0f;
                memcpy(&f32, sp, sizeof(float));
                acc += f32;
            }
        }
        mono[i] = acc / (float)channels;
    }
    free(raw);

    float vol = (volume > 0.05f && volume <= 1.2f) ? volume : 0.85f;
    if (sr == ROSIE_TTS_SAMPLE_RATE) {
        for (size_t i = 0u; i < n_frames; i++) {
            float v = mono[i] * vol;
            mono[i] = (v > 0.99f) ? 0.99f : ((v < -0.99f) ? -0.99f : v);
        }
        *pcm_out = mono;
        *n_out   = n_frames;
        return true;
    }

    size_t out_n = (size_t)((double)n_frames * ((double)ROSIE_TTS_SAMPLE_RATE / (double)sr));
    if (out_n == 0u) { free(mono); return false; }
    float *res = (float *)malloc(out_n * sizeof(float));
    if (!res) { free(mono); return false; }
    double ratio = (double)sr / (double)ROSIE_TTS_SAMPLE_RATE;
    for (size_t i = 0u; i < out_n; i++) {
        double src_pos = (double)i * ratio;
        size_t i0 = (size_t)src_pos;
        if (i0 >= n_frames - 1u) i0 = n_frames - 1u;
        size_t i1 = (i0 + 1u < n_frames) ? (i0 + 1u) : i0;
        double frac = src_pos - (double)i0;
        float v = (float)((double)mono[i0] * (1.0 - frac) + (double)mono[i1] * frac) * vol;
        res[i] = (v > 0.99f) ? 0.99f : ((v < -0.99f) ? -0.99f : v);
    }
    free(mono);
    *pcm_out = res;
    *n_out   = out_n;
    return true;
}
#endif /* !_WIN32 */

#ifndef _WIN32
/* PV-16: validate HTTP(S) URL strictly (no control chars, whitespace, or non-http schemes). */
static bool tts_is_valid_http_url(const char *url) {
    if (!url || !*url) return false;
    if (!rosie_str_starts_with(url, "http://") && !rosie_str_starts_with(url, "https://")) {
        return false;
    }
    const char *host = strstr(url, "://") + 3;
    if (!*host || *host == '/' || *host == '-') return false;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        if (*p <= 0x20u || *p == 0x7Fu) return false;
    }
    return true;
}

/* PV-16: create/verify a 0700 user-private temp directory and pre-create a 0600 WAV file. */
static bool tts_create_private_wav_path(char *wav_path, size_t cap) {
    char *rt = rosie_user_runtime_dir();
    if (!rt) return false;
    char dir[512];
    snprintf(dir, sizeof(dir), "%s/rosie-tts-%lu", rt, (unsigned long)getuid());
    free(rt);

    if (mkdir(dir, (mode_t)0700) != 0 && errno != EEXIST) return false;
    struct stat st;
    if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid()) return false;
    (void)chmod(dir, (mode_t)0700);

    int oflags = O_RDWR | O_CREAT | O_EXCL;
#ifdef O_NOFOLLOW
    oflags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
    oflags |= O_CLOEXEC;
#endif
    static atomic_uint_fast64_t g_wav_seq = 0;
    for (int attempt = 0; attempt < 8; attempt++) {
        uint64_t seq = atomic_fetch_add(&g_wav_seq, 1u) + 1u;
        snprintf(wav_path, cap, "%s/tts_%ld_%llu_%llu.wav",
                 dir, (long)getpid(), (unsigned long long)seq,
                 (unsigned long long)rosie_time_monotonic_us());
        int fd = open(wav_path, oflags, (mode_t)0600);
        if (fd >= 0) {
            (void)fchmod(fd, (mode_t)0600);
            close(fd);
            return true;
        }
        if (errno != EEXIST) return false;
    }
    return false;
}
#endif

/* Pluggable external TTS engine runner (`<models>/tts/<engine>/run_tts` or HTTP `/v1/audio/speech`).
 * PV-16: passes spoken text / JSON payload strictly via stdin pipe (NEVER on argv/cmdline!),
 * JSON-escapes every field, validates `http://`/`https://` URLs with `--`, and uses a 0600 WAV
 * inside a 0700 user-private directory. Zero shell invocation (`fork`+`execv`/`execvp`).
 */
static bool synthesize_external_engine(RosieTts *tts,
                                       const char *engine_name,
                                       const char *text,
                                       const char *lang,
                                       const char *voice,
                                       float speed,
                                       float volume,
                                       bool respect_stop_req,
                                       float **pcm_out,
                                       size_t *n_samples_out) {
#ifdef _WIN32
    (void)tts; (void)engine_name; (void)text; (void)lang; (void)voice;
    (void)speed; (void)volume; (void)respect_stop_req; (void)pcm_out; (void)n_samples_out;
    return false;
#else
    char edir[512];
    if (!rosie_tts_engine_dir(engine_name, edir, sizeof(edir))) return false;
    char runner[576];
    snprintf(runner, sizeof(runner), "%s/run_tts", edir);
    RosieTtsEngineInfo einfo;
    bool has_manifest = rosie_tts_engine_probe(engine_name, &einfo);
    bool use_http = (access(runner, X_OK) != 0 && has_manifest && einfo.http_url[0] != '\0');
    if (access(runner, X_OK) != 0 && !use_http) return false;
    if (use_http && !tts_is_valid_http_url(einfo.http_url)) return false;

    char wav_path[576];
    if (!tts_create_private_wav_path(wav_path, sizeof(wav_path))) return false;

    char sp_str[32];
    snprintf(sp_str, sizeof(sp_str), "%.2f", (double)((speed >= 0.5f && speed <= 2.0f) ? speed : 1.0f));
    /* Locale-independent decimal dot (fixes tr_TR.UTF-8 comma formatting "1,08" breaking Python/JSON!). */
    for (char *p = sp_str; *p; p++) {
        if (*p == ',') *p = '.';
    }

    const char *eff_lang  = (lang && *lang) ? lang : "en";
    const char *eff_voice = (voice && *voice) ? voice : "default";

    /* Build stdin payload before fork() (async-signal-safe child, zero spoken text on argv!). */
    RosieStr payload;
    rosie_str_init(&payload, strlen(text) + 256u);
    if (use_http) {
        rosie_str_append(&payload, "{\"model\":\"");
        rosie_json_append_escaped(&payload, einfo.http_model[0] ? einfo.http_model : "tts-1");
        rosie_str_append(&payload, "\",\"input\":\"");
        rosie_json_append_escaped(&payload, text);
        rosie_str_append(&payload, "\",\"voice\":\"");
        rosie_json_append_escaped(&payload, eff_voice);
        rosie_str_append(&payload, "\",\"response_format\":\"wav\",\"speed\":");
        rosie_str_append(&payload, sp_str);
        rosie_str_append_char(&payload, '}');
    } else {
        rosie_str_append(&payload, text);
    }

    int in_pipe[2] = { -1, -1 };
#ifdef __linux__
    if (pipe2(in_pipe, O_CLOEXEC) != 0) {
        rosie_str_clear(&payload);
        rosie_fs_unlink(wav_path);
        return false;
    }
#else
    if (pipe(in_pipe) != 0) {
        rosie_str_clear(&payload);
        rosie_fs_unlink(wav_path);
        return false;
    }
    (void)fcntl(in_pipe[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(in_pipe[1], F_SETFD, FD_CLOEXEC);
#endif

    pid_t pid = fork();
    if (pid < 0) {
        close(in_pipe[0]);
        close(in_pipe[1]);
        rosie_str_clear(&payload);
        rosie_fs_unlink(wav_path);
        return false;
    }
    if (pid == 0) {
        (void)dup2(in_pipe[0], STDIN_FILENO);
        close(in_pipe[0]);
        close(in_pipe[1]);
        tts_child_close_fds(3);
        if (use_http) {
            /* Universal OpenAI-compatible `/v1/audio/speech` HTTP TTS bridge via stdin (`@-`) + `--`. */
            char *argv[] = {
                "curl", "-sS", "-f", "--max-time", "45",
                "-H", "Content-Type: application/json",
                "--data-binary", "@-",
                "-o", wav_path,
                "--",
                einfo.http_url,
                NULL
            };
            execvp("curl", argv);
            _exit(127);
        }
        char *argv[] = {
            runner,
            "--text-stdin",
            "--lang",  (char *)eff_lang,
            "--voice", (char *)eff_voice,
            "--speed", sp_str,
            "--out",   wav_path,
            NULL
        };
        execv(runner, argv);
        _exit(127);
    }

    close(in_pipe[0]);
    if (payload.data && payload.len > 0u) {
        size_t sent = 0u;
        while (sent < payload.len) {
            ssize_t w = write(in_pipe[1], payload.data + sent, payload.len - sent);
            if (w < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (w == 0) break;
            sent += (size_t)w;
        }
    }
    close(in_pipe[1]);
    rosie_str_clear(&payload);

    int status = 0;
    bool cancelled = false;
    for (;;) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (respect_stop_req && tts && atomic_load(&tts->stop_req)) {
            cancelled = true;
            tts_terminate_and_reap(pid, &status);
            break;
        }
        rosie_sleep_ms(15);
    }

    bool ok = false;
    if (!cancelled && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        ok = load_wav_resampled_44k(wav_path, volume, pcm_out, n_samples_out);
    }
    rosie_fs_unlink(wav_path);
    return ok;
#endif
}

static bool synthesize_with_engine_ex(RosieTts *tts,
                                      const char *engine_name,
                                      const char *text,
                                      const char *lang,
                                      const char *voice,
                                      float speed,
                                      int steps,
                                      float volume,
                                      bool respect_stop_req,
                                      float **pcm_out,
                                      size_t *n_samples_out) {
    if (!tts || !text || !*text || !pcm_out || !n_samples_out) return false;
    *pcm_out = NULL;
    *n_samples_out = 0u;

    /* PV-20 & C-11: snapshot engine & remote client (acquiring ref under lock) cleanly under `mu`. */
    char eng_buf[64];
    tts_mutex_lock(&tts->mu);
    if (engine_name && *engine_name) {
        rosie_strlcpy(eng_buf, engine_name, sizeof(eng_buf));
    } else {
        rosie_strlcpy(eng_buf, tts->engine, sizeof(eng_buf));
    }
    RosieTtsRemoteFn rfn   = tts->remote_fn;
    void            *rud   = tts->remote_ud;
    RosieTtsUnrefFn  runref = tts->remote_unref;
    if (rfn && rud && tts->remote_ref) {
        rud = tts->remote_ref(rud);
    }
    tts_mutex_unlock(&tts->mu);

    const char *eff_lang = (lang && strcmp(lang, "auto") != 0 && strlen(lang) == 2u)
        ? lang : rosie_tts_detect_lang(text, "en");

    char norm_buf[1536];
    rosie_tts_normalize_spoken(text, eff_lang, norm_buf, sizeof(norm_buf));
    const char *eff_text = norm_buf[0] ? norm_buf : text;

    /* Optional VWP1 thin-client remote TTS offload (0 MB local VRAM!) */
    if (rfn) {
        bool rok = rfn(eff_text, eff_lang, voice, speed, volume, pcm_out, n_samples_out, rud);
        if (rud && runref) runref(rud);
        if (rok) return true;
    } else if (rud && runref) {
        runref(rud);
    }
    if (respect_stop_req && atomic_load(&tts->stop_req)) return false;

    if (eng_buf[0] && !rosie_str_ieq(eng_buf, "supertonic3")) {
        if (synthesize_external_engine(tts, eng_buf, eff_text, eff_lang, voice, speed, volume,
                                       respect_stop_req, pcm_out, n_samples_out)) {
            return true;
        }
        if (respect_stop_req && atomic_load(&tts->stop_req)) return false;
        /* Graceful fallback to built-in Supertonic-3 if the pluggable runner is unavailable */
    }

#ifdef ROSIE_HAS_ONNX
    /* H-16: hold `synth_mu` (NOT `mu`) across ONNX loading & inference so GTK UI never stalls! */
    tts_mutex_lock(&tts->synth_mu);
    if (!ensure_loaded_locked(tts, voice)) {
        tts_mutex_unlock(&tts->synth_mu);
        return false;
    }
    bool ok = synthesize_chunk_locked(tts, eff_text, eff_lang, speed, steps, volume,
                                      respect_stop_req, pcm_out, n_samples_out);
    atomic_store(&tts->last_used_us, rosie_time_monotonic_us());
    tts_mutex_unlock(&tts->synth_mu);
    return ok;
#else
    (void)eff_lang; (void)voice; (void)speed; (void)steps; (void)volume;
    return false;
#endif
}

bool rosie_tts_synthesize_with_engine(RosieTts *tts,
                                      const char *engine_name,
                                      const char *text,
                                      const char *lang,
                                      const char *voice,
                                      float speed,
                                      int steps,
                                      float volume,
                                      float **pcm_out,
                                      size_t *n_samples_out) {
    /* Synchronous/server synthesis is isolated from desktop playback barge-in (`stop_req`) so a
     * prior local Escape/stop on desktop NEVER breaks remote phone/satellite TTS requests. */
    return synthesize_with_engine_ex(tts, engine_name, text, lang, voice, speed, steps, volume,
                                     false, pcm_out, n_samples_out);
}

bool rosie_tts_synthesize(RosieTts *tts,
                          const char *text,
                          const char *lang,
                          const char *voice,
                          float speed,
                          int steps,
                          float volume,
                          float **pcm_out,
                          size_t *n_samples_out) {
    /* PV-20: pass NULL so `rosie_tts_synthesize_with_engine` snapshots `tts->engine` under `tts->mu`. */
    return rosie_tts_synthesize_with_engine(tts, NULL,
                                            text, lang, voice, speed, steps, volume,
                                            pcm_out, n_samples_out);
}

/* Split long text cleanly on sentence boundaries for low-TTFA pipelined synthesis.
 * Fast local ONNX (`supertonic3`) and HIP-Graph GPU (`chatterbox`, RTF ~0.29) pipeline sentence 1
 * (>85 chars) so playback begins in ~600-800ms while sentence 2 pre-synthesizes in parallel!
 * Avoids false splits on decimal numbers ("10.98", "v1.5") or short abbreviations ("Dr.", "Mr."). */
static bool is_sentence_boundary(const char *p, size_t i) {
    char c = p[i - 1u];
    if (c != '.' && c != '!' && c != '?') return false;
    if (p[i] != ' ' && p[i] != '\n' && p[i] != '\t') return false;
    if (c == '.') {
        if (i >= 2u && isdigit((unsigned char)p[i - 2u]) && isdigit((unsigned char)p[i + 1u])) return false;
        if (i >= 2u && isalpha((unsigned char)p[i - 2u]) &&
            (i == 2u || isspace((unsigned char)p[i - 3u]))) return false;
        if (i >= 3u && (i == 3u || isspace((unsigned char)p[i - 4u]))) {
            if ((p[i - 3u] == 'D' && p[i - 2u] == 'r') ||
                (p[i - 3u] == 'M' && (p[i - 2u] == 'r' || p[i - 2u] == 's')) ||
                (p[i - 3u] == 'v' && p[i - 2u] == 's') ||
                (p[i - 3u] == 'S' && p[i - 2u] == 't')) {
                return false;
            }
        }
    }
    return true;
}

const char *rosie_tts_next_chunk(const char *p, char *out, size_t cap, bool first_chunk, bool fast_split) {
    (void)first_chunk;
    if (!p || !out || cap < 2u) return NULL;
    while (*p && isspace((unsigned char)*p)) p++;
    if (!*p) return NULL;
    /* Split per natural sentence (up to 255 chars) so normal sentences are NEVER chopped in half
     * mid-clause! If a single run-on sentence exceeds 255 chars, prefer splitting at a comma/semicolon
     * clause boundary before falling back to a plain word space. */
    size_t max_len = (cap > 255u) ? 255u : (cap - 1u);
    size_t len = strlen(p);
    size_t cut = len;
    if (fast_split && len > 65u) {
        for (size_t i = 18u; i < len && i <= max_len; i++) {
            if (is_sentence_boundary(p, i)) {
                cut = i;
                break;
            }
        }
    }
    if (cut > max_len) {
        cut = max_len;
        for (size_t i = max_len; i > 60u; i--) {
            if (is_sentence_boundary(p, i)) { cut = i; break; }
        }
        if (cut == max_len) {
            for (size_t i = max_len; i > 80u; i--) {
                if ((p[i - 1u] == ',' || p[i - 1u] == ';' || p[i - 1u] == ':') &&
                    isspace((unsigned char)p[i])) {
                    cut = i;
                    break;
                }
            }
        }
        if (cut == max_len) {
            for (size_t i = max_len; i > 40u; i--) {
                if (isspace((unsigned char)p[i])) { cut = i; break; }
            }
        }
    }
    if (cut >= cap) cut = cap - 1u;
    /* PV-20: UTF-8 multibyte safety — never split mid-codepoint (back up past continuation bytes). */
    if (cut < len) {
        size_t safe = cut;
        while (safe > 0u && (((unsigned char)p[safe] & 0xC0u) == 0x80u)) {
            safe--;
        }
        if (safe > 0u) {
            cut = safe;
        } else {
            /* Edge case: cap smaller than one codepoint — copy at most cap - 1 bytes to guarantee progress. */
            if (cut == 0u) cut = 1u;
        }
    }
    memcpy(out, p, cut);
    out[cut] = '\0';
    return p + cut;
}

typedef struct {
    RosieTts *tts;
    TtsJob    job;
    char      chunk[260];
    float    *pcm;
    size_t    n_pcm;
    bool      ok;
} TtsPrefetchArg;

static void *tts_prefetch_thread(void *arg) {
    TtsPrefetchArg *pf = (TtsPrefetchArg *)arg;
    pf->ok = synthesize_with_engine_ex(pf->tts, pf->job.engine, pf->chunk,
                                       pf->job.lang, pf->job.voice,
                                       pf->job.speed, pf->job.steps, pf->job.volume,
                                       true, &pf->pcm, &pf->n_pcm);
    return NULL;
}

static void *tts_worker_main(void *arg) {
    RosieTts *t = (RosieTts *)arg;
    for (;;) {
        tts_mutex_lock(&t->mu);
        while (t->q_count == 0u && !t->stream_done_pending && !t->prewarm_req && !t->shutdown_req) {
            tts_cond_wait(&t->cv, &t->mu);
        }
        if (t->shutdown_req) {
            tts_mutex_unlock(&t->mu);
            break;
        }
        if (t->q_count == 0u && t->stream_done_pending) {
            RosieTtsDoneCb done_cb = t->stream_done_cb;
            void          *done_ud = t->stream_done_ud;
            t->stream_done_cb      = NULL;
            t->stream_done_ud      = NULL;
            t->stream_done_pending = false;
            t->stream_active       = false;
            bool ok_done = !atomic_load(&t->stop_req);
            tts_mutex_unlock(&t->mu);
            if (done_cb) {
                if (ok_done) rosie_sleep_ms(45);
                done_cb(ok_done, done_ud);
            }
            continue;
        }
        if (t->prewarm_req && t->q_count == 0u) {
            t->prewarm_req = false;
            char pv[64];
            rosie_strlcpy(pv, t->prewarm_voice[0] ? t->prewarm_voice : "F1", sizeof(pv));
            /* H-16: unlock `mu` BEFORE slow ONNX prewarm load so UI queries never block! */
            tts_mutex_unlock(&t->mu);
#ifdef ROSIE_HAS_ONNX
            tts_mutex_lock(&t->synth_mu);
            (void)ensure_loaded_locked(t, pv);
            tts_mutex_unlock(&t->synth_mu);
#else
            (void)pv;
#endif
            continue;
        }
        TtsJob job = t->queue[t->q_head];
        t->q_head  = (t->q_head + 1u) % TTS_QUEUE_CAP;
        t->q_count--;
        atomic_store(&t->stop_req, false);
        atomic_store(&t->speaking, true);
        tts_mutex_unlock(&t->mu);

        bool all_ok = true;
        const RosieSoundBackend *snd = rosie_sound_backend();
        bool has_gapless = (snd && snd->stream_open && snd->stream_write && snd->stream_close);

        if (has_gapless) {
            /* Gapless continuous playback: ONE PipeWire stream across ALL sentences & streamed
             * queue chunks! Next sentence synthesizes while current sentence plays out of the
             * ring buffer -> 0.0 ms inter-sentence silence gap, zero stream reopen clicks! */
            RosieSoundStream *stream = NULL;
            for (;;) {
                const char *cursor = job.text;
                char chunk[260];
                bool first = true;
                bool fast_split = (rosie_str_ieq(job.engine, "supertonic3") ||
                                   rosie_str_ieq(job.engine, "chatterbox"));
                while (!atomic_load(&t->stop_req)) {
                    cursor = rosie_tts_next_chunk(cursor, chunk, sizeof(chunk), first, fast_split);
                    first = false;
                    if (!cursor) break;

                    float *pcm = NULL;
                    size_t n_pcm = 0u;
                    bool syn_ok = synthesize_with_engine_ex(
                        t, job.engine, chunk, job.lang, job.voice,
                        job.speed, job.steps, job.volume, true, &pcm, &n_pcm
                    );
                    if (syn_ok && pcm && n_pcm > 0u && !atomic_load(&t->stop_req)) {
                        if (!stream) {
                            stream = snd->stream_open(ROSIE_TTS_SAMPLE_RATE, &t->stop_req);
                        }
                        if (stream) {
                            if (!snd->stream_write(stream, pcm, n_pcm)) all_ok = false;
                        } else {
                            all_ok = false;
                        }
                    } else if (!atomic_load(&t->stop_req)) {
                        /* PV-20: propagate synthesis failure so callers/UI never see false success! */
                        all_ok = false;
                    }
                    free(pcm);
                    if (!all_ok || atomic_load(&t->stop_req)) break;
                }

                if (!all_ok || atomic_load(&t->stop_req) || job.on_done != NULL) break;

                /* While current sentence plays out of the ring buffer, wait briefly for the next
                 * streamed sentence from the LLM so we can synthesize & append it GAPLESSLY! */
                bool got_next = false;
                tts_mutex_lock(&t->mu);
                int waited_ms = 0;
                while (t->q_count == 0u && t->stream_active && !t->stream_done_pending &&
                       !t->shutdown_req && !atomic_load(&t->stop_req) && waited_ms < 4000) {
                    tts_cond_timedwait_ms(&t->cv, &t->mu, 50u);
                    waited_ms += 50;
                }
                if (t->q_count > 0u && !t->shutdown_req && !atomic_load(&t->stop_req)) {
                    job = t->queue[t->q_head];
                    t->q_head = (t->q_head + 1u) % TTS_QUEUE_CAP;
                    t->q_count--;
                    got_next = true;
                }
                tts_mutex_unlock(&t->mu);
                if (!got_next) break;
            }

            if (stream) {
                bool drain = all_ok && !atomic_load(&t->stop_req);
                if (!snd->stream_close(stream, drain)) all_ok = false;
            }
        } else {
            /* Fallback path for backends without gapless stream (Win32 / sound_none / tests) */
            const char *cursor = job.text;
            char chunk[260];
            bool first = true;

            float *cur_pcm = NULL;
            size_t cur_n   = 0u;
            bool   cur_ok  = false;

            bool fast_split = (rosie_str_ieq(job.engine, "supertonic3") ||
                               rosie_str_ieq(job.engine, "chatterbox"));
            cursor = rosie_tts_next_chunk(cursor, chunk, sizeof(chunk), first, fast_split);
            first = false;
            if (cursor && !atomic_load(&t->stop_req)) {
                cur_ok = synthesize_with_engine_ex(t, job.engine, chunk, job.lang, job.voice,
                                                   job.speed, job.steps, job.volume, true,
                                                   &cur_pcm, &cur_n);
                if (!cur_ok && !atomic_load(&t->stop_req)) all_ok = false;
            }

            while (cur_ok && cur_pcm && cur_n > 0u && !atomic_load(&t->stop_req)) {
                char next_chunk[260];
                const char *next_cursor = rosie_tts_next_chunk(cursor, next_chunk, sizeof(next_chunk), false, fast_split);
                TtsPrefetchArg pf;
                TtsThread pf_th;
                bool pf_spawned = false;
                if (next_cursor && !atomic_load(&t->stop_req)) {
                    memset(&pf, 0, sizeof(pf));
                    pf.tts = t;
                    pf.job = job;
                    rosie_strlcpy(pf.chunk, next_chunk, sizeof(pf.chunk));
                    if (tts_thread_create(&pf_th, tts_prefetch_thread, &pf)) {
                        pf_spawned = true;
                    }
                }

                if (!atomic_load(&t->stop_req) && snd) {
                    if (snd->play_pcm_blocking) {
                        if (!snd->play_pcm_blocking(cur_pcm, cur_n, ROSIE_TTS_SAMPLE_RATE, &t->stop_req)) {
                            all_ok = false;
                        }
                    } else if (snd->play_pcm) {
                        snd->play_pcm(cur_pcm, cur_n, ROSIE_TTS_SAMPLE_RATE);
                    }
                }
                free(cur_pcm);
                cur_pcm = NULL;
                cur_n   = 0u;
                cur_ok  = false;

                if (pf_spawned) {
                    tts_thread_join(pf_th);
                    cur_pcm = pf.pcm;
                    cur_n   = pf.n_pcm;
                    cur_ok  = pf.ok;
                    cursor  = next_cursor;
                    if (!cur_ok && !atomic_load(&t->stop_req)) all_ok = false;
                } else {
                    cursor = NULL;
                }
            }
            free(cur_pcm);
        }

        bool completed = all_ok && !atomic_load(&t->stop_req);
        tts_mutex_lock(&t->mu);
        if (completed && t->q_count > 0u && !job.on_done) {
            /* Seamless sentence-to-sentence streaming: keep `speaking = true` and drain next! */
            tts_mutex_unlock(&t->mu);
            continue;
        }
        atomic_store(&t->last_spoke_end_us, rosie_time_monotonic_us());
        atomic_store(&t->speaking, false);
        RosieTtsDoneCb done_cb = job.on_done;
        void          *done_ud = job.userdata;
        if (!done_cb && t->stream_done_pending) {
            done_cb = t->stream_done_cb;
            done_ud = t->stream_done_ud;
            t->stream_done_cb      = NULL;
            t->stream_done_ud      = NULL;
            t->stream_done_pending = false;
            t->stream_active       = false;
        }
        tts_mutex_unlock(&t->mu);

        if (done_cb) {
            /* Crisp ~45 ms settle (combined with ~115 ms PipeWire drain + 40 ms pad -> ~180 ms
             * total handoff, zero awkward 1-second silence gap before opening the mic!). */
            if (completed) rosie_sleep_ms(45);
            done_cb(completed, done_ud);
        }
    }
    return NULL;
}

RosieTts *rosie_tts_new(const char *model_dir) {
    RosieTts *t = (RosieTts *)calloc(1u, sizeof(*t));
    if (!t) return NULL;
    resolve_default_dir(model_dir, t->model_dir, sizeof(t->model_dir));
    rosie_strlcpy(t->engine, "supertonic3", sizeof(t->engine));
    t->rng_state = 0x9E3779B97F4A7C15ULL;
    tts_mutex_init(&t->mu);
    tts_mutex_init(&t->synth_mu);
    tts_cond_init(&t->cv);
    atomic_init(&t->stop_req, false);
    atomic_init(&t->speaking, false);
    atomic_init(&t->last_spoke_end_us, 0);
    atomic_init(&t->last_used_us, 0);
    if (tts_thread_create(&t->worker, tts_worker_main, t)) {
        t->worker_alive = true;
    }
    return t;
}

void rosie_tts_free(RosieTts *tts) {
    if (!tts) return;
    atomic_store(&tts->stop_req, true);
    tts_mutex_lock(&tts->mu);
    tts->shutdown_req = true;
    tts->q_head = 0u;
    tts->q_count = 0u;
    tts->stream_done_cb = NULL;
    tts->stream_done_ud = NULL;
    tts->stream_done_pending = false;
    tts->stream_active = false;
    tts_cond_broadcast(&tts->cv);
    tts_mutex_unlock(&tts->mu);
    if (tts->worker_alive) tts_thread_join(tts->worker);

    /* Release any refcounted remote userdata held by TTS. */
    if (tts->remote_ud && tts->remote_unref) {
        tts->remote_unref(tts->remote_ud);
        tts->remote_ud = NULL;
    }

#ifdef ROSIE_HAS_ONNX
    if (tts->api) {
        if (tts->voc_sess) tts->api->ReleaseSession(tts->voc_sess);
        if (tts->vec_sess) tts->api->ReleaseSession(tts->vec_sess);
        if (tts->enc_sess) tts->api->ReleaseSession(tts->enc_sess);
        if (tts->dp_sess)  tts->api->ReleaseSession(tts->dp_sess);
        if (tts->mem_info) tts->api->ReleaseMemoryInfo(tts->mem_info);
        if (tts->env)      tts->api->ReleaseEnv(tts->env);
    }
#endif
    free(tts->indexer);
    free(tts->style_ttl);
    free(tts->style_dp);
    tts_cond_destroy(&tts->cv);
    tts_mutex_destroy(&tts->synth_mu);
    tts_mutex_destroy(&tts->mu);
    free(tts);
}

bool rosie_tts_unload_idle(RosieTts *tts, uint32_t idle_secs) {
    if (!tts || idle_secs == 0u) return false;
#ifdef ROSIE_HAS_ONNX
    if (atomic_load(&tts->speaking)) return false;
    int64_t lu = atomic_load(&tts->last_used_us);
    if (lu <= 0) return false;
    int64_t now = rosie_time_monotonic_us();
    if (now < lu || (now - lu) < (int64_t)idle_secs * 1000000LL) return false;

    tts_mutex_lock(&tts->synth_mu);
    if (!tts->loaded || atomic_load(&tts->speaking)) {
        tts_mutex_unlock(&tts->synth_mu);
        return false;
    }
    int64_t lu2 = atomic_load(&tts->last_used_us);
    int64_t now2 = rosie_time_monotonic_us();
    if (lu2 <= 0 || now2 < lu2 || (now2 - lu2) < (int64_t)idle_secs * 1000000LL) {
        tts_mutex_unlock(&tts->synth_mu);
        return false;
    }
    if (tts->api) {
        if (tts->voc_sess) { tts->api->ReleaseSession(tts->voc_sess); tts->voc_sess = NULL; }
        if (tts->vec_sess) { tts->api->ReleaseSession(tts->vec_sess); tts->vec_sess = NULL; }
        if (tts->enc_sess) { tts->api->ReleaseSession(tts->enc_sess); tts->enc_sess = NULL; }
        if (tts->dp_sess)  { tts->api->ReleaseSession(tts->dp_sess);  tts->dp_sess  = NULL; }
        if (tts->mem_info) { tts->api->ReleaseMemoryInfo(tts->mem_info); tts->mem_info = NULL; }
        if (tts->env)      { tts->api->ReleaseEnv(tts->env);          tts->env      = NULL; }
    }
    free(tts->indexer);   tts->indexer = NULL;
    free(tts->style_ttl); tts->style_ttl = NULL;
    free(tts->style_dp);  tts->style_dp = NULL;
    tts->loaded_voice[0] = '\0';
    tts->loaded = false;
    tts->load_failed = false;
    atomic_store(&tts->last_used_us, 0);
    tts_mutex_unlock(&tts->synth_mu);

    rosie_mem_trim();
    fprintf(stderr, "rosie-tts: idle timeout (%us) — unloaded Supertonic-3 ONNX to reclaim RAM\n", idle_secs);
    fflush(stderr);
    return true;
#else
    (void)tts; (void)idle_secs;
    return false;
#endif
}

bool rosie_tts_is_speaking(const RosieTts *tts) {
    return tts && atomic_load(&tts->speaking);
}

bool rosie_tts_in_echo_guard(const RosieTts *tts, int cooldown_ms) {
    if (!tts) return false;
    if (atomic_load(&tts->speaking)) return true;
    int64_t end_us = atomic_load(&tts->last_spoke_end_us);
    if (end_us <= 0 || cooldown_ms <= 0) return false;
    int64_t now_us = rosie_time_monotonic_us();
    return (now_us >= end_us) && ((now_us - end_us) < (int64_t)cooldown_ms * 1000LL);
}

void rosie_tts_set_remote_fn_ex(RosieTts *tts,
                                RosieTtsRemoteFn fn,
                                void *userdata,
                                RosieTtsRefFn ref_fn,
                                RosieTtsUnrefFn unref_fn) {
    if (!tts) return;
    void *new_ud = userdata;
    if (new_ud && ref_fn) new_ud = ref_fn(new_ud);

    tts_mutex_lock(&tts->mu);
    void           *old_ud    = tts->remote_ud;
    RosieTtsUnrefFn old_unref = tts->remote_unref;
    tts->remote_fn    = fn;
    tts->remote_ud    = new_ud;
    tts->remote_ref   = ref_fn;
    tts->remote_unref = unref_fn;
    tts_mutex_unlock(&tts->mu);

    if (old_ud && old_unref) old_unref(old_ud);
}

void rosie_tts_set_remote_fn(RosieTts *tts, RosieTtsRemoteFn fn, void *userdata) {
    rosie_tts_set_remote_fn_ex(tts, fn, userdata, NULL, NULL);
}

void rosie_tts_stop(RosieTts *tts) {
    if (!tts) return;
    atomic_store(&tts->stop_req, true);
    tts_mutex_lock(&tts->mu);
    tts->q_head = 0u;
    tts->q_count = 0u;
    tts->stream_done_cb = NULL;
    tts->stream_done_ud = NULL;
    tts->stream_done_pending = false;
    tts->stream_active = false;
    tts_mutex_unlock(&tts->mu);
}

#ifndef _WIN32
typedef struct {
    char runner[640];
} TtsPrewarmArg;

static void *tts_prewarm_thread(void *arg) {
    TtsPrewarmArg *pa = (TtsPrewarmArg *)arg;
    if (!pa) return NULL;
    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (devnull >= 0) {
            (void)dup2(devnull, STDOUT_FILENO);
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        tts_child_close_fds(3);
        char *argv[] = { pa->runner, "--prewarm", NULL };
        execv(pa->runner, argv);
        _exit(127);
    } else if (pid > 0) {
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    }
    free(pa);
    return NULL;
}
#endif

void rosie_tts_prewarm_async(RosieTts *tts, const RosieConfig *cfg) {
    if (!tts || !cfg || !cfg->tts_enabled) return;
    const char *eng = (cfg->tts_engine && *cfg->tts_engine) ? cfg->tts_engine : "supertonic3";
    if (rosie_str_ieq(eng, "supertonic3")) {
#ifdef ROSIE_HAS_ONNX
        tts_mutex_lock(&tts->mu);
        if (!tts->loaded && !tts->load_failed && tts->worker_alive) {
            tts->prewarm_req = true;
            rosie_strlcpy(tts->prewarm_voice,
                          (cfg->tts_voice && *cfg->tts_voice) ? cfg->tts_voice : "F1",
                          sizeof(tts->prewarm_voice));
            tts_cond_signal(&tts->cv);
        }
        tts_mutex_unlock(&tts->mu);
#endif
        return;
    }
#ifndef _WIN32
    static atomic_llong g_last_prewarm_us = 0;
    int64_t now = rosie_time_monotonic_us();
    int64_t prev = atomic_load(&g_last_prewarm_us);
    if (prev > 0 && now >= prev && (now - prev) < 30000000LL) return; /* 30s rate limit */

    char edir[512];
    if (!rosie_tts_engine_dir(eng, edir, sizeof(edir))) return;
    char runner[640];
    snprintf(runner, sizeof(runner), "%s/run_tts", edir);
    if (access(runner, X_OK) != 0) return;

    atomic_store(&g_last_prewarm_us, now);
    TtsPrewarmArg *pa = (TtsPrewarmArg *)calloc(1u, sizeof(*pa));
    if (!pa) return;
    rosie_strlcpy(pa->runner, runner, sizeof(pa->runner));
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, tts_prewarm_thread, pa) != 0) {
        free(pa);
    }
    pthread_attr_destroy(&attr);
#else
    (void)eng;
#endif
}

void rosie_tts_release_gpu_memory(const RosieConfig *cfg) {
    if (!cfg || !cfg->tts_enabled) return;
    const char *eng = (cfg->tts_engine && *cfg->tts_engine) ? cfg->tts_engine : "supertonic3";
    if (rosie_str_ieq(eng, "supertonic3")) return;
#ifndef _WIN32
    char edir[512];
    if (!rosie_tts_engine_dir(eng, edir, sizeof(edir))) return;
    char runner[640];
    snprintf(runner, sizeof(runner), "%s/run_tts", edir);
    if (access(runner, X_OK) != 0) return;

    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (devnull >= 0) {
            (void)dup2(devnull, STDOUT_FILENO);
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        tts_child_close_fds(3);
        char *argv[] = { runner, "--unload", NULL };
        execv(runner, argv);
        _exit(127);
    } else if (pid > 0) {
        int64_t deadline = rosie_time_monotonic_us() + 2500000LL;
        int st = 0;
        for (;;) {
            pid_t r = waitpid(pid, &st, WNOHANG);
            if (r == pid) break;
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (rosie_time_monotonic_us() >= deadline) {
                tts_terminate_and_reap(pid, &st);
                break;
            }
            rosie_sleep_ms(15);
        }
    }
#else
    (void)eng;
#endif
}

static void tts_fill_job(TtsJob *j,
                         const RosieConfig *cfg,
                         const char *text,
                         const char *lang,
                         RosieTtsDoneCb on_done,
                         void *userdata) {
    memset(j, 0, sizeof(*j));
    rosie_strlcpy(j->engine, (cfg && cfg->tts_engine && *cfg->tts_engine) ? cfg->tts_engine : "supertonic3",
                  sizeof(j->engine));
    const char *fb = (cfg && cfg->primary_language && *cfg->primary_language) ? cfg->primary_language : "en";
    const char *dl = (lang && strcmp(lang, "auto") != 0 && strlen(lang) == 2u)
        ? lang : rosie_tts_detect_lang(text, fb);
    rosie_tts_normalize_spoken(text, dl, j->text, sizeof(j->text));
    if (!j->text[0]) {
        rosie_strlcpy(j->text, text, sizeof(j->text));
    }
    rosie_strlcpy(j->lang, dl, sizeof(j->lang));
    rosie_strlcpy(j->voice, (cfg && cfg->tts_voice && *cfg->tts_voice) ? cfg->tts_voice : "F1",
                  sizeof(j->voice));
    j->speed    = cfg ? (float)cfg->tts_speed : 1.08f;
    j->volume   = cfg ? (float)cfg->tts_volume : 0.85f;
    j->steps    = cfg ? cfg->tts_steps : 5;
    j->on_done  = on_done;
    j->userdata = userdata;
}

bool rosie_tts_speak_async(RosieTts *tts,
                           const RosieConfig *cfg,
                           const char *text,
                           const char *lang,
                           RosieTtsDoneCb on_done,
                           void *userdata) {
    if (!tts || !text || !*text || !tts->worker_alive) return false;
    if (cfg && !cfg->tts_enabled) return false;

    /* Interrupt any prior utterance cleanly so latest question/update speaks right away */
    atomic_store(&tts->stop_req, true);
    tts_mutex_lock(&tts->mu);
    tts->q_head              = 0u;
    tts->q_count             = 0u;
    tts->stream_done_cb      = NULL;
    tts->stream_done_ud      = NULL;
    tts->stream_done_pending = false;
    tts->stream_active       = false;
    tts_fill_job(&tts->queue[0], cfg, text, lang, on_done, userdata);
    tts->q_count             = 1u;
    tts_cond_signal(&tts->cv);
    tts_mutex_unlock(&tts->mu);
    return true;
}

bool rosie_tts_enqueue_async(RosieTts *tts,
                             const RosieConfig *cfg,
                             const char *text,
                             const char *lang) {
    if (!tts || !text || !*text || !tts->worker_alive) return false;
    if (cfg && !cfg->tts_enabled) return false;

    tts_mutex_lock(&tts->mu);
    if (tts->q_count >= TTS_QUEUE_CAP) {
        tts_mutex_unlock(&tts->mu);
        fprintf(stderr, "rosie-tts: speech queue saturated (%u/%u) — dropping queued utterance\n",
                (unsigned)TTS_QUEUE_CAP, (unsigned)TTS_QUEUE_CAP);
        return false;
    }
    size_t idx = (tts->q_head + tts->q_count) % TTS_QUEUE_CAP;
    tts_fill_job(&tts->queue[idx], cfg, text, lang, NULL, NULL);
    tts->q_count++;
    tts->stream_active       = true;
    tts->stream_done_pending = false;
    tts_cond_signal(&tts->cv);
    tts_mutex_unlock(&tts->mu);
    return true;
}

void rosie_tts_finish_stream(RosieTts *tts,
                             RosieTtsDoneCb on_done,
                             void *userdata) {
    if (!tts || !tts->worker_alive) return;
    tts_mutex_lock(&tts->mu);
    if (!tts->stream_active) {
        tts_mutex_unlock(&tts->mu);
        return;
    }
    tts->stream_done_cb      = on_done;
    tts->stream_done_ud      = userdata;
    tts->stream_done_pending = true;
    tts_cond_signal(&tts->cv);
    tts_mutex_unlock(&tts->mu);
}
