/* Local whisper.cpp live-caption preview backend (PREVIEW_BACKEND=whispercpp).
 *
 * Streaming stability architecture (Phrase-Commit + Strict Longest-Common-Prefix):
 *  - Whisper is non-causal: re-decoding a long sliding window causes earlier words to jump.
 *  - Instead, we separate IMMUTABLE `committed[]` words from the short active phrase `pcm_buf`:
 *      1. When you take a brief breath pause (>= 380 ms below noise_gate_db), the active phrase
 *         is finalized once into `committed[]` and `pcm_buf` resets to 0. Committed words are
 *         carved in stone — Whisper never re-decodes them, so the start and middle NEVER flicker.
 *      2. Within an active phrase (usually 1-4 seconds -> ~25ms on Vulkan0!), only words that
 *         agree across consecutive passes keep their locked vocal envelope; no shifted index
 *         interleaving ever occurs.
 *      3. Dramatic volume-expressive sizing (11.5pt..20.5pt, weight 400..700) is stamped ONCE
 *         from the live PipeWire PCM envelope when each word first arrives, then locked forever.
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

/* Max single uninterrupted phrase before soft-commit (~8 seconds @ 16 kHz = 512 KB). */
#define PHRASE_MAX_SAMPLES    (VOX_AUDIO_SAMPLE_RATE * 8)
/* Need at least 0.40s of speech before the first partial decode of a phrase. */
#define PHRASE_MIN_SAMPLES    (VOX_AUDIO_SAMPLE_RATE * 40 / 100)
/* Minimum fresh samples (~0.20s) before decoding again. */
#define PHRASE_MIN_DELTA      (VOX_AUDIO_SAMPLE_RATE / 5)
/* Silence duration (~380 ms) that finalizes & locks the active phrase into committed[]. */
#define PAUSE_COMMIT_SAMPLES  (VOX_AUDIO_SAMPLE_RATE * 38 / 100)
#define PREVIEW_NO_SPEECH_MAX 0.50f

typedef struct {
    char *text;
    char *norm;
    float u_start;
    float u_peak;
    float u_end;
} StyledWord;

static void styled_word_free(gpointer ptr) {
    StyledWord *w = (StyledWord *)ptr;
    if (!w) return;
    g_free(w->text);
    g_free(w->norm);
    g_free(w);
}

static StyledWord *styled_word_clone(const StyledWord *src) {
    StyledWord *w = g_new0(StyledWord, 1);
    w->text    = g_strdup(src->text);
    w->norm    = g_strdup(src->norm);
    w->u_start = src->u_start;
    w->u_peak  = src->u_peak;
    w->u_end   = src->u_end;
    return w;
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

    /* Active phrase PCM buffer (reset cleanly to 0 on every breath/pause commit!). */
    float                  *pcm_buf;
    size_t                  pcm_len;
    size_t                  silence_tail_samples;
    bool                    phrase_has_speech;
    uint64_t                phrase_total_samples;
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
    float                   min_rms;
    float                   min_peak;
};

static void whisper_quiet_log(enum ggml_log_level level, const char *text, void *userdata) {
    (void)level;
    (void)text;
    (void)userdata;
}

static char *resolve_model_path(const char *spec) {
    if (!spec || !*spec) return NULL;
    if (g_path_is_absolute(spec)) return g_strdup(spec);
    const char *data_dir = g_get_user_data_dir();
    g_autofree char *fname = g_str_has_suffix(spec, ".bin")
        ? g_strdup(spec)
        : g_strdup_printf("ggml-%s.bin", spec);
    char *voxtype_path = g_build_filename(data_dir, "voxtype", "models", fname, NULL);
    if (g_file_test(voxtype_path, G_FILE_TEST_EXISTS)) return voxtype_path;
    g_free(voxtype_path);
    return g_build_filename(data_dir, "voxglow", "models", fname, NULL);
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

/* Audio capture thread callback: appends into active phrase buffer & tracks silence tail. */
static void on_audio_samples(const float *samples, size_t count, void *userdata) {
    VoxPreviewEngine *e = (VoxPreviewEngine *)userdata;
    if (!atomic_load(&e->active) || !samples || count == 0) return;

    float peak = 0.0f;
    float rms  = compute_audio_stats(samples, count, &peak);
    bool is_speech = (rms >= e->min_rms && peak >= e->min_peak);

    g_mutex_lock(&e->pcm_lock);
    if (!e->phrase_has_speech && !is_speech) {
        /* Drop leading silence before speech starts so Whisper gets crisp speech from sample 0. */
        size_t keep = MIN(count, (size_t)(VOX_AUDIO_SAMPLE_RATE / 8)); /* keep 125ms pre-roll */
        memcpy(e->pcm_buf, samples + (count - keep), keep * sizeof(float));
        e->pcm_len = keep;
        g_mutex_unlock(&e->pcm_lock);
        return;
    }

    if (is_speech) {
        e->phrase_has_speech    = true;
        e->silence_tail_samples = 0;
    } else {
        e->silence_tail_samples += count;
    }

    size_t space = (e->pcm_len < PHRASE_MAX_SAMPLES) ? (PHRASE_MAX_SAMPLES - e->pcm_len) : 0;
    size_t to_copy = MIN(count, space);
    if (to_copy > 0) {
        memcpy(e->pcm_buf + e->pcm_len, samples, to_copy * sizeof(float));
        e->pcm_len += to_copy;
    }
    e->phrase_total_samples += (uint64_t)count;
    g_mutex_unlock(&e->pcm_lock);
}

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
    if (!dev) dev = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_IGPU);
    return dev;
}

static bool ensure_model_loaded(VoxPreviewEngine *e) {
    if (!e->model_path || !g_file_test(e->model_path, G_FILE_TEST_EXISTS)) return false;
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

static char *run_whisper_phrase(VoxPreviewEngine *e, const float *pcm, size_t n, int n_threads) {
    int audio_ctx = (int)((n * 1500ULL) / (VOX_AUDIO_SAMPLE_RATE * 30ULL)) + 96;
    audio_ctx = CLAMP(audio_ctx, 192, 1500);

    struct whisper_full_params wparams = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    wparams.n_threads        = n_threads;
    wparams.audio_ctx        = audio_ctx;
    wparams.language         = (e->language && *e->language) ? e->language : "auto";
    wparams.translate        = false;
    wparams.no_context       = true;
    wparams.no_timestamps    = true;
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

    if (whisper_full(e->ctx, wparams, pcm, (int)n) != 0) return NULL;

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

    if (fresh->len == 0) return NULL;
    return g_string_free(g_steal_pointer(&fresh), FALSE);
}

/* Update ONLY the short active phrase using strict Longest-Common-Prefix matching.
 * Words matching the previous pass keep their exact locked vocal envelope; brand-new
 * words get their vocal envelope stamped ONCE from the live PipeWire PCM slice.
 */
static GPtrArray *build_active_phrase_words(
    const GPtrArray        *prev_phrase,
    const char             *fresh_text,
    const float            *recent_pcm,
    size_t                  recent_n,
    const VoxPreviewEngine *e
) {
    GPtrArray *next = g_ptr_array_new_with_free_func(styled_word_free);
    if (!fresh_text || !*fresh_text) return next;

    g_auto(GStrv) raw = g_strsplit_set(fresh_text, " \t\n\r", -1);
    g_autoptr(GPtrArray) tokens = g_ptr_array_new();
    for (size_t i = 0; raw && raw[i]; i++) {
        if (*raw[i]) g_ptr_array_add(tokens, raw[i]);
    }
    if (tokens->len == 0) return next;

    /* Compute strict Longest Common Prefix with prev_phrase (stops at first mismatch!). */
    guint lcp = 0;
    guint limit = prev_phrase ? MIN(prev_phrase->len, tokens->len) : 0;
    while (lcp < limit) {
        const StyledWord *pw = (const StyledWord *)g_ptr_array_index(prev_phrase, lcp);
        const char       *nt = (const char *)g_ptr_array_index(tokens, lcp);
        g_autofree char  *nk = normalize_word_key(nt);
        if (g_strcmp0(pw->norm, nk) != 0) break;
        lcp++;
    }

    /* Keep LCP words verbatim with their ORIGINAL locked loudness (zero jitter!). */
    for (guint i = 0; i < lcp; i++) {
        const StyledWord *pw = (const StyledWord *)g_ptr_array_index(prev_phrase, i);
        g_ptr_array_add(next, styled_word_clone(pw));
    }

    /* Stamp vocal intensity ONCE for the newly arrived tail words from recent PCM. */
    size_t third = recent_n / 3;
    float u0 = slice_norm_u(recent_pcm,             third > 0 ? third : recent_n, e->gate_db, e->ceil_db, e->gain);
    float u1 = slice_norm_u(recent_pcm + third,     third > 0 ? third : recent_n, e->gate_db, e->ceil_db, e->gain);
    float u2 = slice_norm_u(recent_pcm + third * 2, recent_n - third * 2,         e->gate_db, e->ceil_db, e->gain);
    float u_max = fmaxf(u0, fmaxf(u1, u2));

    guint new_n = tokens->len - lcp;
    for (guint k = 0; k < new_n; k++) {
        const char *nt = (const char *)g_ptr_array_index(tokens, lcp + k);
        float frac = (new_n > 1) ? ((float)k / (float)(new_n - 1)) : 0.5f;
        float base_u = (frac < 0.5f)
            ? (u0 + (u1 - u0) * (frac * 2.0f))
            : (u1 + (u2 - u1) * ((frac - 0.5f) * 2.0f));
        float peak_u = CLAMP(0.50f * base_u + 0.50f * u_max, 0.0f, 1.0f);

        StyledWord *sw = g_new0(StyledWord, 1);
        sw->text    = g_strdup(nt);
        sw->norm    = normalize_word_key(nt);
        sw->u_start = CLAMP(base_u * 0.80f, 0.0f, 1.0f);
        sw->u_peak  = peak_u;
        sw->u_end   = CLAMP(base_u * 0.86f, 0.0f, 1.0f);
        g_ptr_array_add(next, sw);
    }
    return next;
}

static void render_word_list(
    const GPtrArray   *committed,
    const GPtrArray   *active_phrase,
    VoxExpressiveMode  mode,
    GString           *plain_out,
    GString           *markup_out
) {
    /* Combine immutable committed[] + short active_phrase[], showing newest ~18 words. */
    guint total = committed->len + (active_phrase ? active_phrase->len : 0);
    guint start = (total > 18) ? (total - 18) : 0;

    for (guint idx = start; idx < total; idx++) {
        const StyledWord *w = (idx < committed->len)
            ? (const StyledWord *)g_ptr_array_index(committed, idx)
            : (const StyledWord *)g_ptr_array_index(active_phrase, idx - committed->len);

        if (idx > start) {
            g_string_append_c(plain_out, ' ');
            if (mode != VOX_EXPR_OFF) g_string_append_c(markup_out, ' ');
        }
        g_string_append(plain_out, w->text);
        if (mode == VOX_EXPR_OFF) continue;

        /* Expressive scale: 11.5pt (soft whisper) .. 15pt (normal) .. 20.5pt (bold emphasis). */
        if (mode == VOX_EXPR_WORD) {
            float u = w->u_peak;
            double pt = 11.5 + 9.0 * pow((double)u, 0.85);
            int size_pango = ((int)lrint(pt * 2.0)) * 512;
            int weight = (u >= 0.80f) ? 700 : ((u >= 0.55f) ? 600 : ((u >= 0.25f) ? 500 : 400));
            g_autofree char *esc = g_markup_escape_text(w->text, -1);
            g_string_append_printf(markup_out, "<span size=\"%d\" weight=\"%d\">%s</span>",
                                   size_pango, weight, esc);
        } else {
            long nchars = g_utf8_strlen(w->text, -1);
            if (nchars <= 0) continue;

            int cur_size = -1;
            int cur_weight = -1;
            long ci = 0;
            for (const char *p = w->text; *p; p = g_utf8_next_char(p), ci++) {
                const char *next = g_utf8_next_char(p);
                double t = (nchars > 1) ? ((double)ci / (double)(nchars - 1)) : 0.5;
                double arch = sin(t * G_PI);
                double edge = w->u_start * (1.0 - t) + w->u_end * t;
                double u = CLAMP(edge * (1.0 - 0.60 * arch) + w->u_peak * (0.60 * arch), 0.0, 1.0);

                double pt = 11.5 + 9.0 * pow(u, 0.85);
                int size_pango = ((int)lrint(pt * 2.0)) * 512;
                int weight = (u >= 0.80f) ? 700 : ((u >= 0.55f) ? 600 : ((u >= 0.25f) ? 500 : 400));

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
    if (!ensure_model_loaded(e)) return NULL;

    g_autofree float *snapshot = g_new0(float, PHRASE_MAX_SAMPLES);
    g_autoptr(GPtrArray) committed     = g_ptr_array_new_with_free_func(styled_word_free);
    GPtrArray           *active_phrase = g_ptr_array_new_with_free_func(styled_word_free);
    g_autofree char     *last_written  = NULL;

    int n_threads = e->threads > 0 ? e->threads : CLAMP((int)g_get_num_processors() / 2, 2, 6);

    while (atomic_load(&e->active)) {
        gint64 end_time = g_get_monotonic_time() + (gint64)e->interval_ms * 1000LL;
        g_mutex_lock(&e->wake_lock);
        while (atomic_load(&e->active)) {
            if (!g_cond_wait_until(&e->wake_cond, &e->wake_lock, end_time)) break;
        }
        g_mutex_unlock(&e->wake_lock);

        if (!atomic_load(&e->active)) break;

        size_t   n = 0;
        uint64_t delta = 0;
        bool     should_commit_phrase = false;

        g_mutex_lock(&e->pcm_lock);
        bool pause_reached = e->phrase_has_speech && (e->silence_tail_samples >= PAUSE_COMMIT_SAMPLES);
        bool buf_full      = e->phrase_has_speech && (e->pcm_len >= PHRASE_MAX_SAMPLES);

        if (pause_reached || buf_full) {
            /* Finalize this phrase once, then reset pcm_buf to 0 so earlier words NEVER change! */
            n = e->pcm_len;
            if (n > 0) memcpy(snapshot, e->pcm_buf, n * sizeof(float));
            delta = (e->phrase_total_samples > e->last_inferred_total)
                ? (e->phrase_total_samples - e->last_inferred_total)
                : (uint64_t)n;
            e->pcm_len              = 0;
            e->silence_tail_samples = 0;
            e->phrase_has_speech    = false;
            e->phrase_total_samples = 0;
            e->last_inferred_total  = 0;
            should_commit_phrase    = true;
        } else if (e->phrase_has_speech &&
                   e->pcm_len >= PHRASE_MIN_SAMPLES &&
                   e->phrase_total_samples >= e->last_inferred_total + PHRASE_MIN_DELTA) {
            n = e->pcm_len;
            delta = e->phrase_total_samples - e->last_inferred_total;
            memcpy(snapshot, e->pcm_buf, n * sizeof(float));
            e->last_inferred_total = e->phrase_total_samples;
        }
        g_mutex_unlock(&e->pcm_lock);

        if (n < PHRASE_MIN_SAMPLES) {
            if (should_commit_phrase && active_phrase->len > 0) {
                for (guint i = 0; i < active_phrase->len; i++) {
                    g_ptr_array_add(committed, styled_word_clone(g_ptr_array_index(active_phrase, i)));
                }
                g_ptr_array_set_size(active_phrase, 0);
            }
            continue;
        }

        g_autofree char *fresh = run_whisper_phrase(e, snapshot, n, n_threads);
        if (!atomic_load(&e->active)) break;

        if (fresh) {
            size_t tail_n = (size_t)MIN((uint64_t)n, MAX(delta, (uint64_t)(VOX_AUDIO_SAMPLE_RATE / 2)));
            GPtrArray *next_phrase = build_active_phrase_words(
                active_phrase, fresh, snapshot + (n - tail_n), tail_n, e
            );
            g_ptr_array_unref(active_phrase);
            active_phrase = next_phrase;
        }

        if (should_commit_phrase && active_phrase->len > 0) {
            /* Permanently lock every word from this completed breath/phrase into committed[]! */
            for (guint i = 0; i < active_phrase->len; i++) {
                g_ptr_array_add(committed, styled_word_clone(g_ptr_array_index(active_phrase, i)));
            }
            g_ptr_array_set_size(active_phrase, 0);
        }

        g_autoptr(GString) plain  = g_string_new(NULL);
        g_autoptr(GString) markup = g_string_new(NULL);
        render_word_list(committed, active_phrase, e->expressive, plain, markup);

        if (plain->len > 0 && g_strcmp0(plain->str, last_written) != 0 && atomic_load(&e->active)) {
            g_free(last_written);
            last_written = g_strdup(plain->str);
            vox_write_atomic(e->output_path, plain->str);
            if (e->expressive != VOX_EXPR_OFF && markup->len > 0 && e->markup_path) {
                vox_write_atomic(e->markup_path, markup->str);
            }
        }
    }

    g_ptr_array_unref(active_phrase);
    return NULL;
}

static VoxPreviewEngine *whispercpp_create(void) {
    VoxPreviewEngine *e = g_new0(VoxPreviewEngine, 1);
    e->pcm_buf = g_new0(float, PHRASE_MAX_SAMPLES);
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
    e->pcm_len              = 0;
    e->silence_tail_samples = 0;
    e->phrase_has_speech    = false;
    e->phrase_total_samples = 0;
    e->last_inferred_total  = 0;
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
