/* Header-only shared live-preview engine helpers (DRY core for preview_gemma4 & preview_whispercpp).
 *
 * Encapsulates:
 *   - Phrase PCM buffer, VAD speech-span tracking, and pause-commit scheduling
 *   - UTF-8 text sanitization with fixed post-g_strstrip() length check (PV-19)
 *   - Strict LCP active-phrase word stability + vocal loudness envelope sampling
 *   - Structured JSON (`live_preview.json`) + plain UTF-8 (`live_preview.txt`) atomic updates
 */
#ifndef ROSIE_PREVIEW_COMMON_H
#define ROSIE_PREVIEW_COMMON_H

#include "audio/audio.h"
#include "preview.h"

#include <glib.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PREVIEW_PAUSE_COMMIT_SAMPLES (VOX_AUDIO_SAMPLE_RATE * 75 / 100)
#define PREVIEW_YELL_CEILING_DB      (-6.0)

typedef struct {
    char *text;
    char *norm;
    float u_start;
    float u_peak;
    float u_end;
} PreviewStyledWord;

typedef struct {
    VoxAudioStream *audio;
    GThread        *worker;
    GMutex          pcm_lock;
    GMutex          wake_lock;
    GCond           wake_cond;
    atomic_bool     active;

    float          *pcm_buf;
    size_t          pcm_max_samples;
    size_t          pcm_len;
    size_t          silence_tail_samples;
    bool            phrase_has_speech;
    uint64_t        phrase_total_samples;
    uint64_t        last_speech_total;
    uint64_t        last_inferred_total;
    uint64_t        last_inferred_speech_total;

    char           *output_path;
    char           *json_path;
    char           *pause_buffer_path;
    char           *language;
    int             interval_ms;
    double          gate_db;
    double          gain;
    float           min_rms;
    float           min_peak;
} PreviewCommon;

typedef float (*PreviewMeasureSliceFn)(const float *pcm, size_t n, double gate_db, double gain);
typedef char *(*PreviewInferPhraseFn)(void *backend_ctx, const float *pcm, size_t n);

static inline void preview_styled_word_free(gpointer ptr) {
    PreviewStyledWord *w = (PreviewStyledWord *)ptr;
    if (!w) return;
    g_free(w->text);
    g_free(w->norm);
    g_free(w);
}

static inline PreviewStyledWord *preview_styled_word_clone(const PreviewStyledWord *src) {
    PreviewStyledWord *w = g_new0(PreviewStyledWord, 1);
    w->text    = g_strdup(src->text);
    w->norm    = g_strdup(src->norm);
    w->u_start = src->u_start;
    w->u_peak  = src->u_peak;
    w->u_end   = src->u_end;
    return w;
}

static inline float preview_compute_audio_stats(const float *pcm, size_t n, float *peak_out) {
    if (!pcm || n == 0) {
        if (peak_out) *peak_out = 0.0f;
        return 0.0f;
    }
    double sum_sq = 0.0;
    float  peak   = 0.0f;
    for (size_t i = 0; i < n; i++) {
        float a = fabsf(pcm[i]);
        if (a > peak) peak = a;
        sum_sq += (double)pcm[i] * (double)pcm[i];
    }
    if (peak_out) *peak_out = peak;
    return (float)sqrt(sum_sq / (double)n);
}

static inline void preview_common_init(PreviewCommon *c, size_t max_samples) {
    c->pcm_max_samples = max_samples;
    c->pcm_buf = g_new0(float, max_samples);
    g_mutex_init(&c->pcm_lock);
    g_mutex_init(&c->wake_lock);
    g_cond_init(&c->wake_cond);
    atomic_init(&c->active, false);
}

static inline void preview_common_reset_pcm(PreviewCommon *c) {
    g_mutex_lock(&c->pcm_lock);
    c->pcm_len                    = 0;
    c->silence_tail_samples       = 0;
    c->phrase_has_speech          = false;
    c->phrase_total_samples       = 0;
    c->last_speech_total          = 0;
    c->last_inferred_total        = 0;
    c->last_inferred_speech_total = 0;
    g_mutex_unlock(&c->pcm_lock);
}

static inline void preview_common_set_paths(PreviewCommon *c, const VoxPaths *paths, const VoxConfig *cfg) {
    g_free(c->output_path);
    g_free(c->json_path);
    g_free(c->pause_buffer_path);
    g_free(c->language);
    c->output_path       = g_strdup(paths->live_preview);
    c->json_path         = g_strdup(paths->live_preview_json);
    c->pause_buffer_path = g_strdup(paths->pause_buffer);
    c->language          = vox_active_language(paths, cfg);
}

static inline void preview_common_stop_audio_and_join(PreviewCommon *c) {
    if (c->audio) {
        vox_audio_backend()->stop(c->audio);
        c->audio = NULL;
    }
    g_mutex_lock(&c->wake_lock);
    g_cond_signal(&c->wake_cond);
    g_mutex_unlock(&c->wake_lock);
    if (c->worker) {
        g_thread_join(c->worker);
        c->worker = NULL;
    }
}

static inline void preview_common_clear(PreviewCommon *c) {
    g_free(c->pcm_buf);
    g_free(c->output_path);
    g_free(c->json_path);
    g_free(c->pause_buffer_path);
    g_free(c->language);
    g_mutex_clear(&c->pcm_lock);
    g_mutex_clear(&c->wake_lock);
    g_cond_clear(&c->wake_cond);
}

static inline void preview_on_audio_samples(const float *samples, size_t count, void *userdata) {
    PreviewCommon *c = (PreviewCommon *)userdata;
    if (!c || !samples || count == 0 || !atomic_load(&c->active)) return;

    float peak = 0.0f;
    float rms  = preview_compute_audio_stats(samples, count, &peak);
    bool  is_speech = (rms >= c->min_rms && peak >= c->min_peak);

    g_mutex_lock(&c->pcm_lock);
    if (!c->phrase_has_speech && !is_speech) {
        size_t keep = MIN(count, (size_t)(VOX_AUDIO_SAMPLE_RATE / 8));
        if (keep > c->pcm_max_samples) keep = c->pcm_max_samples;
        memcpy(c->pcm_buf, samples + (count - keep), keep * sizeof(float));
        c->pcm_len = keep;
        g_mutex_unlock(&c->pcm_lock);
        return;
    }

    if (is_speech) {
        c->phrase_has_speech    = true;
        c->silence_tail_samples = 0;
    } else {
        c->silence_tail_samples += count;
    }

    size_t space   = (c->pcm_len < c->pcm_max_samples) ? (c->pcm_max_samples - c->pcm_len) : 0;
    size_t to_copy = MIN(count, space);
    if (to_copy > 0) {
        memcpy(c->pcm_buf + c->pcm_len, samples, to_copy * sizeof(float));
        c->pcm_len += to_copy;
    }
    c->phrase_total_samples += (uint64_t)count;
    if (is_speech) {
        c->last_speech_total = c->phrase_total_samples;
    }
    g_mutex_unlock(&c->pcm_lock);
}

/* PV-19 fix: recompute strlen(out->str) after g_strstrip() so trailing whitespace
 * never leaves a stale out->len breaking bracketed hallucination filtering! */
static inline char *preview_sanitize_text(const char *raw) {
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
    size_t len = strlen(out->str);
    out->len = len;
    if (!has_alnum || len == 0) return NULL;
    if ((out->str[0] == '[' && out->str[len - 1] == ']') ||
        (out->str[0] == '(' && out->str[len - 1] == ')') ||
        (out->str[0] == '*' && out->str[len - 1] == '*')) {
        return NULL;
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

static inline char *preview_normalize_word_key(const char *word) {
    g_autofree char *lower = g_utf8_strdown(word, -1);
    g_autoptr(GString) out = g_string_new(NULL);
    for (const char *p = lower; *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (g_unichar_isalnum(ch)) g_string_append_unichar(out, ch);
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

static inline void preview_find_speech_span(
    const float *pcm,
    size_t       n,
    float        min_rms,
    size_t      *start_out,
    size_t      *end_out
) {
    const size_t frame = VOX_AUDIO_SAMPLE_RATE / 20; /* 50 ms */
    size_t first = n;
    size_t last  = 0;

    for (size_t pos = 0; pos + frame <= n; pos += frame) {
        float pk = 0.0f;
        float r  = preview_compute_audio_stats(pcm + pos, frame, &pk);
        if (r >= min_rms * 0.75f) {
            if (first == n) first = pos;
            last = pos + frame;
        }
    }
    if (first >= last) {
        *start_out = 0;
        *end_out   = n;
    } else {
        *start_out = first;
        *end_out   = last;
    }
}

static inline size_t preview_count_speech_ms(const float *pcm, size_t n, float min_rms) {
    const size_t frame = VOX_AUDIO_SAMPLE_RATE / 20; /* 50 ms */
    size_t active_frames = 0;
    for (size_t pos = 0; pos + frame <= n; pos += frame) {
        float pk = 0.0f;
        float r  = preview_compute_audio_stats(pcm + pos, frame, &pk);
        if (r >= min_rms * 0.85f) active_frames++;
    }
    return active_frames * 50;
}

static inline GPtrArray *preview_build_active_phrase_words(
    const GPtrArray       *prev_phrase,
    const char            *fresh_text,
    const float           *snapshot,
    size_t                 snap_len,
    const PreviewCommon   *c,
    PreviewMeasureSliceFn  measure_fn
) {
    GPtrArray *next = g_ptr_array_new_with_free_func(preview_styled_word_free);
    if (!fresh_text || !*fresh_text) return next;

    g_auto(GStrv) raw = g_strsplit_set(fresh_text, " \t\n\r", -1);
    g_autoptr(GPtrArray) tokens = g_ptr_array_new();
    for (size_t i = 0; raw && raw[i]; i++) {
        if (*raw[i]) g_ptr_array_add(tokens, raw[i]);
    }
    if (tokens->len == 0) return next;

    guint lcp = 0;
    guint limit = prev_phrase ? MIN(prev_phrase->len, tokens->len) : 0;
    while (lcp < limit) {
        const PreviewStyledWord *pw = (const PreviewStyledWord *)g_ptr_array_index(prev_phrase, lcp);
        const char              *nt = (const char *)g_ptr_array_index(tokens, lcp);
        g_autofree char         *nk = preview_normalize_word_key(nt);
        if (g_strcmp0(pw->norm, nk) != 0) break;
        lcp++;
    }

    for (guint i = 0; i < lcp; i++) {
        g_ptr_array_add(next, preview_styled_word_clone(g_ptr_array_index(prev_phrase, i)));
    }

    size_t sp0 = 0, sp1 = snap_len;
    preview_find_speech_span(snapshot, snap_len, c->min_rms, &sp0, &sp1);
    size_t sp_len = (sp1 > sp0) ? (sp1 - sp0) : 1;

    size_t total_chars = 0;
    for (guint i = 0; i < tokens->len; i++) {
        total_chars += (size_t)MAX(1L, g_utf8_strlen((const char *)g_ptr_array_index(tokens, i), -1));
    }

    size_t char_cursor = 0;
    for (guint i = 0; i < tokens->len; i++) {
        const char *nt = (const char *)g_ptr_array_index(tokens, i);
        size_t wchars = (size_t)MAX(1L, g_utf8_strlen(nt, -1));

        if (i >= lcp) {
            size_t s0 = sp0 + (sp_len * char_cursor) / total_chars;
            size_t s1 = sp0 + (sp_len * (char_cursor + wchars)) / total_chars;
            if (s1 <= s0 + 160) s1 = MIN(sp1, s0 + 800);
            size_t wlen  = (s1 > s0) ? (s1 - s0) : 1;
            size_t third = wlen / 3;

            float u0 = measure_fn(snapshot + s0,             third > 0 ? third : wlen, c->gate_db, c->gain);
            float u1 = measure_fn(snapshot + s0 + third,     third > 0 ? third : wlen, c->gate_db, c->gain);
            float u2 = measure_fn(snapshot + s0 + third * 2, wlen - third * 2,         c->gate_db, c->gain);
            float u_pk = fmaxf(u0, fmaxf(u1, u2));

            PreviewStyledWord *sw = g_new0(PreviewStyledWord, 1);
            sw->text    = g_strdup(nt);
            sw->norm    = preview_normalize_word_key(nt);
            sw->u_start = u0;
            sw->u_peak  = u_pk;
            sw->u_end   = u2;
            g_ptr_array_add(next, sw);
        }
        char_cursor += wchars;
    }
    return next;
}

static inline void preview_serialize(
    const GPtrArray *committed,
    const GPtrArray *active_phrase,
    GString         *plain_out,
    char           **json_out
) {
    guint total = committed->len + (active_phrase ? active_phrase->len : 0);
    guint start = (total > 26) ? (total - 26) : 0;

    g_autoptr(JsonBuilder) b = json_builder_new();
    json_builder_begin_array(b);

    for (guint idx = start; idx < total; idx++) {
        const PreviewStyledWord *w = (idx < committed->len)
            ? (const PreviewStyledWord *)g_ptr_array_index(committed, idx)
            : (const PreviewStyledWord *)g_ptr_array_index(active_phrase, idx - committed->len);

        if (idx > start) g_string_append_c(plain_out, ' ');
        g_string_append(plain_out, w->text);

        json_builder_begin_object(b);
        json_builder_set_member_name(b, "t");
        json_builder_add_string_value(b, w->text);
        json_builder_set_member_name(b, "a");
        json_builder_add_double_value(b, (double)w->u_start);
        json_builder_set_member_name(b, "p");
        json_builder_add_double_value(b, (double)w->u_peak);
        json_builder_set_member_name(b, "b");
        json_builder_add_double_value(b, (double)w->u_end);
        json_builder_end_object(b);
    }
    json_builder_end_array(b);

    g_autoptr(JsonNode) root = json_builder_get_root(b);
    g_autoptr(JsonGenerator) gen = json_generator_new();
    json_generator_set_root(gen, root);
    *json_out = json_generator_to_data(gen, NULL);
}

static inline void preview_run_worker_loop(
    PreviewCommon        *c,
    void                 *backend_ctx,
    size_t                phrase_min_samples,
    size_t                phrase_min_delta,
    PreviewInferPhraseFn  infer_fn,
    PreviewMeasureSliceFn measure_fn
) {
    g_autofree float *snapshot = g_new0(float, c->pcm_max_samples);
    g_autoptr(GPtrArray) committed     = g_ptr_array_new_with_free_func(preview_styled_word_free);
    GPtrArray           *active_phrase = g_ptr_array_new_with_free_func(preview_styled_word_free);
    g_autofree char     *last_written  = NULL;

    if (c->pause_buffer_path) {
        g_autofree char *prev_buf = vox_read_trimmed(c->pause_buffer_path);
        if (prev_buf) {
            g_auto(GStrv) raw = g_strsplit_set(prev_buf, " \t\n\r", -1);
            for (size_t i = 0; raw && raw[i]; i++) {
                if (!*raw[i]) continue;
                PreviewStyledWord *sw = g_new0(PreviewStyledWord, 1);
                sw->text    = g_strdup(raw[i]);
                sw->norm    = preview_normalize_word_key(raw[i]);
                sw->u_start = 0.45f;
                sw->u_peak  = 0.45f;
                sw->u_end   = 0.45f;
                g_ptr_array_add(committed, sw);
            }
        }
    }

    while (atomic_load(&c->active)) {
        gint64 end_time = g_get_monotonic_time() + (gint64)c->interval_ms * 1000LL;
        g_mutex_lock(&c->wake_lock);
        while (atomic_load(&c->active)) {
            if (!g_cond_wait_until(&c->wake_cond, &c->wake_lock, end_time)) break;
        }
        g_mutex_unlock(&c->wake_lock);

        if (!atomic_load(&c->active)) break;

        size_t n = 0;
        bool   should_commit_phrase = false;

        g_mutex_lock(&c->pcm_lock);
        bool pause_reached     = c->phrase_has_speech && (c->silence_tail_samples >= PREVIEW_PAUSE_COMMIT_SAMPLES);
        bool buf_full          = c->phrase_has_speech && (c->pcm_len >= c->pcm_max_samples);
        bool has_unseen_speech = (c->last_speech_total > c->last_inferred_speech_total);

        if (pause_reached || buf_full) {
            if (has_unseen_speech && c->pcm_len >= phrase_min_samples) {
                n = c->pcm_len;
                memcpy(snapshot, c->pcm_buf, n * sizeof(float));
            }
            c->pcm_len                    = 0;
            c->silence_tail_samples       = 0;
            c->phrase_has_speech          = false;
            c->phrase_total_samples       = 0;
            c->last_speech_total          = 0;
            c->last_inferred_total        = 0;
            c->last_inferred_speech_total = 0;
            should_commit_phrase          = true;
        } else if (c->phrase_has_speech &&
                   has_unseen_speech &&
                   c->pcm_len >= phrase_min_samples &&
                   c->phrase_total_samples >= c->last_inferred_total + phrase_min_delta) {
            n = c->pcm_len;
            memcpy(snapshot, c->pcm_buf, n * sizeof(float));
            c->last_inferred_total        = c->phrase_total_samples;
            c->last_inferred_speech_total = c->last_speech_total;
        }
        g_mutex_unlock(&c->pcm_lock);

        if (n < phrase_min_samples) {
            if (should_commit_phrase && active_phrase->len > 0) {
                for (guint i = 0; i < active_phrase->len; i++) {
                    g_ptr_array_add(committed, preview_styled_word_clone(g_ptr_array_index(active_phrase, i)));
                }
                g_ptr_array_set_size(active_phrase, 0);
            }
            continue;
        }

        g_autofree char *fresh = infer_fn(backend_ctx, snapshot, n);
        if (!atomic_load(&c->active)) break;

        if (fresh) {
            GPtrArray *next_phrase = preview_build_active_phrase_words(
                active_phrase, fresh, snapshot, n, c, measure_fn
            );
            g_ptr_array_unref(active_phrase);
            active_phrase = next_phrase;
        }

        if (should_commit_phrase && active_phrase->len > 0) {
            for (guint i = 0; i < active_phrase->len; i++) {
                g_ptr_array_add(committed, preview_styled_word_clone(g_ptr_array_index(active_phrase, i)));
            }
            g_ptr_array_set_size(active_phrase, 0);
        }

        g_autoptr(GString) plain = g_string_new(NULL);
        g_autofree char   *json  = NULL;
        preview_serialize(committed, active_phrase, plain, &json);

        if (plain->len > 0 && g_strcmp0(plain->str, last_written) != 0 && atomic_load(&c->active)) {
            g_free(last_written);
            last_written = g_strdup(plain->str);
            vox_write_atomic(c->output_path, plain->str);
            if (json && c->json_path) {
                vox_write_atomic(c->json_path, json);
            }
        }
    }

    g_ptr_array_unref(active_phrase);
}

#endif /* ROSIE_PREVIEW_COMMON_H */
