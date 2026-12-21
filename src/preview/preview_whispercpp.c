/* Local whisper.cpp live-caption preview backend (PREVIEW_BACKEND=whispercpp).
 *
 * Design notes (C17 + GLib):
 *  - Lazy-loads the configured preview model on first recording and requires a real GPU
 *    backend when use_gpu = true (prevents silent CPU-only spikes on desktops without ggml-vulkan).
 *  - Stabilizes live words across rolling Whisper passes (prefix lock) so earlier words never
 *    flicker or rewrite once spoken.
 *  - Stamps & LOCKS each newly spoken word's vocal intensity envelope (start/peak/end) once
 *    from the live PipeWire PCM audio when the word arrives, producing smooth, zero-jitter
 *    character-wave ("char") or whole-word ("word") kinetic typography.
 */
#include "preview.h"

#include "audio/audio.h"

#include <ggml-backend.h>
#include <glib.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <whisper.h>

/* Rolling 12-second audio window at 16 kHz mono float (~768 KB RAM). */
#define PREVIEW_MAX_SAMPLES   (VOX_AUDIO_SAMPLE_RATE * 12)
/* Need at least 0.50s of audio before attempting the first live preview. */
#define PREVIEW_MIN_SAMPLES   (VOX_AUDIO_SAMPLE_RATE * 50 / 100)
/* Minimum fresh samples (~0.25s) before re-running inference. */
#define PREVIEW_MIN_DELTA     (VOX_AUDIO_SAMPLE_RATE / 4)
#define PREVIEW_NO_SPEECH_MAX 0.50f

typedef struct {
    char *text;
    char *norm;
    float u_start;
    float u_peak;
    float u_end;
    int   stable_hits;
} LockedWord;

static void locked_word_free(gpointer ptr) {
    LockedWord *w = (LockedWord *)ptr;
    if (!w) return;
    g_free(w->text);
    g_free(w->norm);
    g_free(w);
}

struct VoxPreviewEngine {
    struct whisper_context *ctx;
    char                   *loaded_model_path;
    bool                    loaded_use_gpu;

    VoxAudioStream         *audio;
    GThread                *worker;
    GMutex                  pcm_lock;
    GMutex                  wake_lock;
    GCond                   wake_cond;
    atomic_bool             active;

    float                  *pcm_buf;
    size_t                  pcm_len;
    uint64_t                total_samples;       /* monotonic count — never stalls when ring fills */
    uint64_t                last_inferred_total;

    /* Per-session snapshot copied from config & paths on start() */
    char                   *model_path;
    char                   *output_path;
    char                   *markup_path;
    char                   *language;
    VoxExpressiveMode       expressive;
    int                     interval_ms;
    int                     threads;
    bool                    use_gpu;
    double                  gate_db;
    double                  ceil_db;
    double                  gain;
    float                   min_rms;             /* derived from [audio] noise_gate_db */
    float                   min_peak;
};

/* Silence whisper.cpp's verbose model-load stderr logs so systemd journal stays clean. */
static void whisper_quiet_log(enum ggml_log_level level, const char *text, void *userdata) {
    (void)level;
    (void)text;
    (void)userdata;
}

static char *resolve_model_path(const char *spec) {
    if (!spec || !*spec) return NULL;
    if (g_path_is_absolute(spec)) {
        return g_strdup(spec);
    }
    const char *data_dir = g_get_user_data_dir();
    g_autofree char *fname = g_str_has_suffix(spec, ".bin")
        ? g_strdup(spec)
        : g_strdup_printf("ggml-%s.bin", spec);
    char *voxtype_path = g_build_filename(data_dir, "voxtype", "models", fname, NULL);
    if (g_file_test(voxtype_path, G_FILE_TEST_EXISTS)) {
        return voxtype_path;
    }
    g_free(voxtype_path);
    return g_build_filename(data_dir, "voxglow", "models", fname, NULL);
}

/* Audio capture thread callback: append new samples into the rolling 12s buffer. */
static void on_audio_samples(const float *samples, size_t count, void *userdata) {
    VoxPreviewEngine *e = (VoxPreviewEngine *)userdata;
    if (!atomic_load(&e->active) || !samples || count == 0) return;

    g_mutex_lock(&e->pcm_lock);
    if (count >= PREVIEW_MAX_SAMPLES) {
        memcpy(e->pcm_buf, samples + (count - PREVIEW_MAX_SAMPLES), PREVIEW_MAX_SAMPLES * sizeof(float));
        e->pcm_len = PREVIEW_MAX_SAMPLES;
    } else if (e->pcm_len + count <= PREVIEW_MAX_SAMPLES) {
        memcpy(e->pcm_buf + e->pcm_len, samples, count * sizeof(float));
        e->pcm_len += count;
    } else {
        size_t overflow = (e->pcm_len + count) - PREVIEW_MAX_SAMPLES;
        memmove(e->pcm_buf, e->pcm_buf + overflow, (e->pcm_len - overflow) * sizeof(float));
        memcpy(e->pcm_buf + (e->pcm_len - overflow), samples, count * sizeof(float));
        e->pcm_len = PREVIEW_MAX_SAMPLES;
    }
    e->total_samples += (uint64_t)count;
    g_mutex_unlock(&e->pcm_lock);
}

static float compute_audio_stats(const float *buf, size_t n, float *peak_out) {
    if (!buf || n == 0) {
        if (peak_out) *peak_out = 0.0f;
        return 0.0f;
    }
    double sum = 0.0;
    float peak = 0.0f;
    for (size_t i = 0; i < n; i++) {
        float a = fabsf(buf[i]);
        if (a > peak) peak = a;
        sum += (double)buf[i] * (double)buf[i];
    }
    if (peak_out) *peak_out = peak;
    return (float)sqrt(sum / (double)n);
}

static float slice_norm_u(
    const float *buf,
    size_t       n,
    double       gate_db,
    double       ceil_db,
    double       gain
) {
    if (!buf || n == 0) return 0.42f;
    float peak = 0.0f;
    float rms  = compute_audio_stats(buf, n, &peak);
    double db  = 20.0 * log10((double)rms + 1e-6);
    double span = fmax(6.0, ceil_db - gate_db);
    return (float)CLAMP(((db - gate_db) / span) * gain, 0.0, 1.0);
}

/* Sanitize raw Whisper segment bytes into guaranteed valid, printable UTF-8. */
static char *sanitize_preview_segment(const char *raw) {
    if (!raw || !*raw) return NULL;
    g_autofree char *valid = g_utf8_validate(raw, -1, NULL)
        ? g_strdup(raw)
        : g_utf8_make_valid(raw, -1);

    g_autoptr(GString) out = g_string_new(NULL);
    bool has_alnum = false;
    for (const char *p = valid; *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (ch == 0xFFFD || g_unichar_iscntrl(ch)) continue;
        if (g_unichar_isalnum(ch)) has_alnum = true;
        g_string_append_unichar(out, ch);
    }

    g_strstrip(out->str);
    if (!has_alnum || out->len == 0) return NULL;

    size_t len = out->len;
    if ((out->str[0] == '[' && out->str[len - 1] == ']') ||
        (out->str[0] == '(' && out->str[len - 1] == ')') ||
        (out->str[0] == '*' && out->str[len - 1] == '*')) {
        return NULL;
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

static char *normalize_word_key(const char *word) {
    g_autofree char *lower = g_utf8_strdown(word, -1);
    g_autoptr(GString) out = g_string_new(NULL);
    for (const char *p = lower; *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (g_unichar_isalnum(ch)) g_string_append_unichar(out, ch);
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

static void ensure_ggml_loaded(void) {
    static bool g_ggml_loaded = false;
    if (!g_ggml_loaded) {
        ggml_backend_load_all();
        if (ggml_backend_dev_count() == 0) {
            ggml_backend_load_all_from_path("/usr/lib/ggml");
        }
        g_ggml_loaded = true;
    }
}

static ggml_backend_dev_t find_gpu_device(void) {
    ensure_ggml_loaded();
    ggml_backend_dev_t dev = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU);
    if (!dev) {
        dev = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_IGPU);
    }
    return dev;
}

static bool ensure_model_loaded(VoxPreviewEngine *e) {
    if (!e->model_path || !g_file_test(e->model_path, G_FILE_TEST_EXISTS)) {
        return false;
    }
    if (e->ctx && g_strcmp0(e->loaded_model_path, e->model_path) == 0 &&
        e->loaded_use_gpu == e->use_gpu) {
        return true;
    }

    if (e->ctx) {
        whisper_free(e->ctx);
        e->ctx = NULL;
    }
    g_clear_pointer(&e->loaded_model_path, g_free);

    whisper_log_set(whisper_quiet_log, NULL);
    ensure_ggml_loaded();
    if (ggml_backend_dev_count() == 0) return false;

    /* Safety guard: when use_gpu = true, never silently fall back to CPU-only inference. */
    if (e->use_gpu && !find_gpu_device()) return false;

    struct whisper_context_params cparams = whisper_context_default_params();
    cparams.use_gpu    = e->use_gpu;
    cparams.flash_attn = e->use_gpu;

    e->ctx = whisper_init_from_file_with_params(e->model_path, cparams);
    if (!e->ctx) return false;

    e->loaded_model_path = g_strdup(e->model_path);
    e->loaded_use_gpu    = e->use_gpu;
    return true;
}

/* Reconcile fresh Whisper words against our locked prefix, stamping live audio loudness ONCE
 * for brand-new words so earlier words NEVER jump in size, weight, or wording.
 */
static void update_locked_words(
    GPtrArray        *locked,
    const char       *fresh_text,
    const float      *recent_pcm,
    size_t            recent_n,
    const VoxPreviewEngine *e
) {
    g_auto(GStrv) raw_words = g_strsplit_set(fresh_text, " \t\n\r", -1);
    g_autoptr(GPtrArray) words = g_ptr_array_new();
    for (size_t i = 0; raw_words && raw_words[i]; i++) {
        if (*raw_words[i]) g_ptr_array_add(words, raw_words[i]);
    }
    if (words->len == 0) return;

    /* Measure 3-point vocal envelope (start, mid, end) of the freshest speech slice. */
    size_t third = recent_n / 3;
    float u0 = slice_norm_u(recent_pcm,                     third > 0 ? third : recent_n, e->gate_db, e->ceil_db, e->gain);
    float u1 = slice_norm_u(recent_pcm + third,             third > 0 ? third : recent_n, e->gate_db, e->ceil_db, e->gain);
    float u2 = slice_norm_u(recent_pcm + third * 2,         recent_n - third * 2,         e->gate_db, e->ceil_db, e->gain);
    float u_max = fmaxf(u0, fmaxf(u1, u2));

    /* Compute how many prefix words match or are already firmly locked. */
    guint common = MIN(locked->len, words->len);
    for (guint i = 0; i < common; i++) {
        LockedWord *lw = (LockedWord *)g_ptr_array_index(locked, i);
        const char *nw = (const char *)g_ptr_array_index(words, i);
        g_autofree char *nk = normalize_word_key(nw);

        if (g_strcmp0(lw->norm, nk) == 0) {
            /* Same word: increment stability and NEVER touch its locked loudness! */
            lw->stable_hits++;
            if (lw->stable_hits < 2) {
                g_free(lw->text);
                lw->text = g_strdup(nw);
            }
        } else if (lw->stable_hits >= 2 && i + 2 < words->len) {
            /* Firmly locked earlier word: ignore Whisper jitter on old prefix words. */
            continue;
        } else {
            /* Tail word revised while still being spoken: update text, keep locked envelope. */
            g_free(lw->text);
            g_free(lw->norm);
            lw->text = g_strdup(nw);
            lw->norm = g_steal_pointer(&nk);
            lw->stable_hits = 1;
        }
    }

    /* Trim any uncommitted tail words if Whisper shortened the trailing fragment. */
    while (locked->len > words->len) {
        LockedWord *tail = (LockedWord *)g_ptr_array_index(locked, locked->len - 1);
        if (tail->stable_hits >= 2) break;
        g_ptr_array_remove_index(locked, locked->len - 1);
    }

    /* Append brand-new words and stamp their locked vocal envelope ONCE! */
    guint new_count = (words->len > locked->len) ? (words->len - locked->len) : 0;
    for (guint k = 0; k < new_count; k++) {
        const char *nw = (const char *)g_ptr_array_index(words, locked->len);
        /* Give each new word in a multi-word burst its own gentle slice of the recent envelope. */
        float frac = (new_count > 1) ? ((float)k / (float)(new_count - 1)) : 0.5f;
        float base_u = (frac < 0.5f)
            ? (u0 + (u1 - u0) * (frac * 2.0f))
            : (u1 + (u2 - u1) * ((frac - 0.5f) * 2.0f));
        float peak_u = CLAMP(0.55f * base_u + 0.45f * u_max, 0.0f, 1.0f);

        LockedWord *lw = g_new0(LockedWord, 1);
        lw->text        = g_strdup(nw);
        lw->norm        = normalize_word_key(nw);
        lw->u_start     = CLAMP(base_u * 0.86f, 0.0f, 1.0f);
        lw->u_peak      = peak_u;
        lw->u_end       = CLAMP(base_u * 0.90f, 0.0f, 1.0f);
        lw->stable_hits = 1;
        g_ptr_array_add(locked, lw);
    }
}

/* Render locked words into plain UTF-8 + tasteful, smooth Pango markup (13.5pt..17.5pt). */
static void render_locked_words(
    const GPtrArray   *locked,
    VoxExpressiveMode  mode,
    GString           *plain_out,
    GString           *markup_out
) {
    /* Keep the last ~18 words so the 3-line floating caption stays clean and current. */
    guint start = (locked->len > 18) ? (locked->len - 18) : 0;

    for (guint i = start; i < locked->len; i++) {
        const LockedWord *lw = (const LockedWord *)g_ptr_array_index(locked, i);
        if (i > start) {
            g_string_append_c(plain_out, ' ');
            if (mode != VOX_EXPR_OFF) g_string_append_c(markup_out, ' ');
        }
        g_string_append(plain_out, lw->text);
        if (mode == VOX_EXPR_OFF) continue;

        if (mode == VOX_EXPR_WORD) {
            float u = lw->u_peak;
            double pt = 13.5 + 4.0 * (double)u; /* tasteful 13.5pt..17.5pt range */
            int size_pango = ((int)lrint(pt * 2.0)) * 512;
            int weight = (u >= 0.78f) ? 700 : ((u >= 0.50f) ? 600 : ((u >= 0.22f) ? 500 : 400));
            g_autofree char *esc = g_markup_escape_text(lw->text, -1);
            g_string_append_printf(markup_out, "<span size=\"%d\" weight=\"%d\">%s</span>",
                                   size_pango, weight, esc);
        } else {
            /* Smooth character-by-character vocal arch inside each locked word. */
            long nchars = g_utf8_strlen(lw->text, -1);
            if (nchars <= 0) continue;

            int cur_size = -1;
            int cur_weight = -1;
            long idx = 0;
            for (const char *p = lw->text; *p; p = g_utf8_next_char(p), idx++) {
                const char *next = g_utf8_next_char(p);
                double t = (nchars > 1) ? ((double)idx / (double)(nchars - 1)) : 0.5;
                /* Smooth cosine arch peaking near the stressed center of the word. */
                double arch = sin(t * G_PI);
                double edge = lw->u_start * (1.0 - t) + lw->u_end * t;
                double u = CLAMP(edge * (1.0 - 0.55 * arch) + lw->u_peak * (0.55 * arch), 0.0, 1.0);

                double pt = 13.5 + 4.0 * u; /* smooth 13.5pt..17.5pt (zero violent line jumps) */
                int size_pango = ((int)lrint(pt * 2.0)) * 512;
                int weight = (u >= 0.78) ? 700 : ((u >= 0.50) ? 600 : ((u >= 0.22) ? 500 : 400));

                if (size_pango != cur_size || weight != cur_weight) {
                    if (cur_size != -1) g_string_append(markup_out, "</span>");
                    g_string_append_printf(markup_out, "<span size=\"%d\" weight=\"%d\">",
                                           size_pango, weight);
                    cur_size = size_pango;
                    cur_weight = weight;
                }
                g_autofree char *esc = g_markup_escape_text(p, (gssize)(next - p));
                g_string_append(markup_out, esc);
            }
            if (cur_size != -1) g_string_append(markup_out, "</span>");
        }
    }
}

static gpointer preview_worker_thread(gpointer arg) {
    VoxPreviewEngine *e = (VoxPreviewEngine *)arg;
    if (!ensure_model_loaded(e)) {
        return NULL;
    }

    g_autofree float *snapshot = g_new0(float, PREVIEW_MAX_SAMPLES);
    g_autoptr(GPtrArray) locked_words = g_ptr_array_new_with_free_func(locked_word_free);
    g_autofree char *last_written_plain = NULL;
    int n_threads = e->threads > 0 ? e->threads : CLAMP((int)g_get_num_processors() / 2, 2, 6);

    while (atomic_load(&e->active)) {
        gint64 end_time = g_get_monotonic_time() + (gint64)e->interval_ms * 1000LL;
        g_mutex_lock(&e->wake_lock);
        while (atomic_load(&e->active)) {
            if (!g_cond_wait_until(&e->wake_cond, &e->wake_lock, end_time)) {
                break;
            }
        }
        g_mutex_unlock(&e->wake_lock);

        if (!atomic_load(&e->active)) break;

        size_t n = 0;
        uint64_t delta = 0;
        g_mutex_lock(&e->pcm_lock);
        if (e->pcm_len >= PREVIEW_MIN_SAMPLES &&
            e->total_samples >= e->last_inferred_total + PREVIEW_MIN_DELTA) {
            n = e->pcm_len;
            delta = e->total_samples - e->last_inferred_total;
            memcpy(snapshot, e->pcm_buf, n * sizeof(float));
            e->last_inferred_total = e->total_samples;
        }
        g_mutex_unlock(&e->pcm_lock);

        if (n == 0) continue;

        /* Gate strictly on newest ~0.5s slice so pauses immediately stop inference. */
        size_t tail_n = (size_t)MIN((uint64_t)n, MAX(delta, (uint64_t)(VOX_AUDIO_SAMPLE_RATE / 2)));
        float tail_peak = 0.0f;
        float tail_rms  = compute_audio_stats(snapshot + (n - tail_n), tail_n, &tail_peak);
        if (tail_rms < e->min_rms || tail_peak < e->min_peak) continue;

        int audio_ctx = (int)((n * 1500ULL) / (VOX_AUDIO_SAMPLE_RATE * 30ULL)) + 128;
        audio_ctx = CLAMP(audio_ctx, 256, 1500);

        struct whisper_full_params wparams = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        wparams.n_threads        = n_threads;
        wparams.audio_ctx        = audio_ctx;
        wparams.language         = (e->language && *e->language) ? e->language : "auto";
        wparams.translate        = false;
        wparams.no_context       = true;
        wparams.no_timestamps    = true; /* fast & stable — loudness comes from locked live PCM! */
        wparams.single_segment   = false;
        wparams.print_special    = false;
        wparams.print_progress   = false;
        wparams.print_realtime   = false;
        wparams.print_timestamps = false;
        wparams.suppress_blank   = true;
        wparams.suppress_nst     = true;
        wparams.temperature      = 0.0f;
        wparams.temperature_inc  = 0.0f;
        wparams.entropy_thold    = 2.0f;
        wparams.logprob_thold    = -0.8f;
        wparams.no_speech_thold  = PREVIEW_NO_SPEECH_MAX;
        wparams.initial_prompt   = NULL;

        if (whisper_full(e->ctx, wparams, snapshot, (int)n) != 0) {
            continue;
        }
        if (!atomic_load(&e->active)) break;

        g_autoptr(GString) fresh = g_string_new(NULL);
        int n_seg = whisper_full_n_segments(e->ctx);
        for (int i = 0; i < n_seg; i++) {
            if (whisper_full_get_segment_no_speech_prob(e->ctx, i) >= PREVIEW_NO_SPEECH_MAX) {
                continue;
            }
            g_autofree char *clean = sanitize_preview_segment(whisper_full_get_segment_text(e->ctx, i));
            if (!clean) continue;
            if (fresh->len > 0) g_string_append_c(fresh, ' ');
            g_string_append(fresh, clean);
        }

        if (fresh->len == 0 || !atomic_load(&e->active)) continue;

        update_locked_words(locked_words, fresh->str, snapshot + (n - tail_n), tail_n, e);

        g_autoptr(GString) plain  = g_string_new(NULL);
        g_autoptr(GString) markup = g_string_new(NULL);
        render_locked_words(locked_words, e->expressive, plain, markup);

        /* Skip redundant disk/HUD updates when the visible caption hasn't changed. */
        if (plain->len > 0 && g_strcmp0(plain->str, last_written_plain) != 0 && atomic_load(&e->active)) {
            g_free(last_written_plain);
            last_written_plain = g_strdup(plain->str);
            vox_write_atomic(e->output_path, plain->str);
            if (e->expressive != VOX_EXPR_OFF && markup->len > 0 && e->markup_path) {
                vox_write_atomic(e->markup_path, markup->str);
            }
        }
    }
    return NULL;
}

static VoxPreviewEngine *whispercpp_create(void) {
    VoxPreviewEngine *e = g_new0(VoxPreviewEngine, 1);
    e->pcm_buf = g_new0(float, PREVIEW_MAX_SAMPLES);
    g_mutex_init(&e->pcm_lock);
    g_mutex_init(&e->wake_lock);
    g_cond_init(&e->wake_cond);
    atomic_init(&e->active, false);
    return e;
}

static void whispercpp_stop(VoxPreviewEngine *e) {
    if (!e) return;
    if (!atomic_exchange(&e->active, false)) return;

    if (e->audio) {
        vox_audio_backend()->stop(e->audio);
        e->audio = NULL;
    }

    g_mutex_lock(&e->wake_lock);
    g_cond_signal(&e->wake_cond);
    g_mutex_unlock(&e->wake_lock);

    if (e->worker) {
        g_thread_join(e->worker);
        e->worker = NULL;
    }
}

static void whispercpp_start(VoxPreviewEngine *e, const VoxConfig *cfg, const VoxPaths *paths) {
    if (!e || !cfg || !paths || !cfg->preview_enabled) return;
    if (g_strcmp0(vox_audio_backend()->name, "none") == 0) return;

    whispercpp_stop(e);

    g_autofree char *mpath = resolve_model_path(cfg->preview_model);
    if (!mpath || !g_file_test(mpath, G_FILE_TEST_EXISTS)) return;

    g_free(e->model_path);
    g_free(e->output_path);
    g_free(e->markup_path);
    g_free(e->language);
    e->model_path     = g_steal_pointer(&mpath);
    e->output_path    = g_strdup(paths->live_preview);
    e->markup_path    = g_strdup(paths->live_preview_markup);
    e->language       = g_strdup(cfg->preview_language ? cfg->preview_language : "auto");
    e->expressive     = cfg->preview_expressive;
    e->interval_ms    = cfg->preview_interval_ms;
    e->threads        = cfg->preview_threads;
    e->use_gpu        = cfg->preview_use_gpu;
    e->gate_db        = cfg->audio_noise_gate_db;
    e->ceil_db        = cfg->audio_ceiling_db;
    e->gain           = cfg->audio_gain;
    e->min_rms        = (float)pow(10.0, cfg->audio_noise_gate_db / 20.0);
    e->min_peak       = fmaxf(e->min_rms * 3.0f, 0.03f);

    g_mutex_lock(&e->pcm_lock);
    e->pcm_len             = 0;
    e->total_samples       = 0;
    e->last_inferred_total = 0;
    g_mutex_unlock(&e->pcm_lock);

    atomic_store(&e->active, true);
    e->audio = vox_audio_backend()->start(on_audio_samples, e);
    if (!e->audio) {
        atomic_store(&e->active, false);
        return;
    }

    e->worker = g_thread_new("voxglow-preview", preview_worker_thread, e);
}

static void whispercpp_destroy(VoxPreviewEngine *e) {
    if (!e) return;
    whispercpp_stop(e);
    if (e->ctx) {
        whisper_free(e->ctx);
        e->ctx = NULL;
    }
    g_free(e->loaded_model_path);
    g_free(e->model_path);
    g_free(e->output_path);
    g_free(e->markup_path);
    g_free(e->language);
    g_free(e->pcm_buf);
    g_mutex_clear(&e->pcm_lock);
    g_mutex_clear(&e->wake_lock);
    g_cond_clear(&e->wake_cond);
    g_free(e);
}

static bool whispercpp_check_health(const VoxConfig *cfg, char *detail_out, size_t detail_cap) {
    if (!cfg->preview_enabled) {
        snprintf(detail_out, detail_cap, "disabled in config.toml ([preview] enabled = false)");
        return true;
    }
    if (g_strcmp0(vox_audio_backend()->name, "none") == 0) {
        snprintf(detail_out, detail_cap, "AUDIO_BACKEND=none (live preview inactive)");
        return true;
    }
    g_autofree char *mpath = resolve_model_path(cfg->preview_model);
    if (!mpath || !g_file_test(mpath, G_FILE_TEST_EXISTS)) {
        snprintf(detail_out, detail_cap, "model '%s' not found (expected %s; run: voxtype setup --download --model %s)",
                 cfg->preview_model ? cfg->preview_model : "small",
                 mpath ? mpath : "unset",
                 cfg->preview_model ? cfg->preview_model : "small");
        return false;
    }

    ggml_backend_dev_t gpu = find_gpu_device();
    if (cfg->preview_use_gpu && !gpu) {
        snprintf(detail_out, detail_cap,
                 "GPU backend missing (install ggml-vulkan on Arch/CachyOS, or set use_gpu=false with model=tiny)");
        return false;
    }

    snprintf(detail_out, detail_cap, "audio=%s | device=%s | model=%s | expressive=%s | interval=%dms",
             vox_audio_backend()->name,
             (cfg->preview_use_gpu && gpu) ? ggml_backend_dev_name(gpu) : "CPU",
             cfg->preview_model,
             vox_expressive_name(cfg->preview_expressive),
             cfg->preview_interval_ms);
    return true;
}

static const VoxPreviewBackend kWhisperCppPreview = {
    .name         = "whispercpp",
    .create       = whispercpp_create,
    .start        = whispercpp_start,
    .stop         = whispercpp_stop,
    .destroy      = whispercpp_destroy,
    .check_health = whispercpp_check_health,
};

const VoxPreviewBackend *vox_preview_backend(void) {
    return &kWhisperCppPreview;
}
