/* Real-time live kinetic caption preview powered by shared Gemma 4 Audio (PREVIEW_BACKEND=gemma4).
 *
 * Shares the EXACT SAME resident Gemma 4 model + audio mmproj (`rosie_gemma_ctx`) as final ASR
 * and Voice Edit — ZERO Whisper dependency, ZERO extra VRAM!
 *
 * Uses Rosie's battle-tested phrase-commit + strict LCP stability + vocal energy mapping:
 *  - Separates IMMUTABLE `committed[]` words from the short active phrase (0.45s .. 9.0s).
 *  - Commits a phrase on a true breath pause (>= 750 ms below noise_gate_db) or 9s cap.
 *  - Maps each word proportionally across the active speech span for smooth expressive typography.
 *  - Yields immediately (< 8 ms via atomic token-level cancel/preempt) the instant recording stops!
 */
#include "preview.h"

#include "audio/audio.h"
#include "core/rosie_gemma_ctx.h"
#include "core/rosie_prompt.h"
#include "hallucination.h"

#include <glib.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PHRASE_MAX_SAMPLES    (VOX_AUDIO_SAMPLE_RATE * 6)
#define PHRASE_MIN_SAMPLES    (VOX_AUDIO_SAMPLE_RATE * 50 / 100)
#define PHRASE_MIN_DELTA      (VOX_AUDIO_SAMPLE_RATE * 35 / 100)
#define PAUSE_COMMIT_SAMPLES  (VOX_AUDIO_SAMPLE_RATE * 75 / 100)
#define YELL_CEILING_DB       (-6.0)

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
    VoxAudioStream   *audio;
    GThread          *worker;
    GMutex            pcm_lock;
    GMutex            wake_lock;
    GCond             wake_cond;
    atomic_bool       active;

    float            *pcm_buf;
    size_t            pcm_len;
    size_t            silence_tail_samples;
    bool              phrase_has_speech;
    uint64_t          phrase_total_samples;
    uint64_t          last_speech_total;
    uint64_t          last_inferred_total;
    uint64_t          last_inferred_speech_total;

    VoxConfig         cfg_copy;
    char             *output_path;
    char             *json_path;
    char             *pause_buffer_path;
    char             *language;
    int               interval_ms;
    double            gate_db;
    double            gain;
    float             min_rms;
    float             min_peak;
};

static float compute_audio_stats(const float *pcm, size_t n, float *peak_out) {
    double sum_sq = 0.0;
    float  peak   = 0.0f;
    for (size_t i = 0; i < n; i++) {
        float a = fabsf(pcm[i]);
        if (a > peak) peak = a;
        sum_sq += (double)pcm[i] * (double)pcm[i];
    }
    if (peak_out) *peak_out = peak;
    return (n > 0) ? (float)sqrt(sum_sq / (double)n) : 0.0f;
}

static float measure_slice_u(const float *pcm, size_t n, double gate_db, double gain) {
    if (!pcm || n == 0) return 0.35f;
    float peak = 0.0f;
    float rms  = compute_audio_stats(pcm, n, &peak);
    double rms_db  = (rms > 1e-6f)  ? (20.0 * log10((double)rms  * gain)) : -90.0;
    double peak_db = (peak > 1e-6f) ? (20.0 * log10((double)peak * gain)) : -90.0;
    double eff_db  = rms_db * 0.45 + peak_db * 0.55;
    double span    = fmax(12.0, YELL_CEILING_DB - gate_db);
    double lin     = (eff_db - gate_db) / span;
    if (lin < 0.0) lin = 0.0;
    if (lin > 1.0) lin = 1.0;
    return (float)pow(lin, 0.78);
}

static void on_audio_samples(const float *samples, size_t count, void *userdata) {
    VoxPreviewEngine *e = (VoxPreviewEngine *)userdata;
    if (!e || !samples || count == 0 || !atomic_load(&e->active)) return;

    float peak = 0.0f;
    float rms  = compute_audio_stats(samples, count, &peak);
    bool  is_speech = (rms >= e->min_rms && peak >= e->min_peak);

    g_mutex_lock(&e->pcm_lock);
    if (!e->phrase_has_speech && !is_speech) {
        size_t keep = MIN(count, (size_t)(VOX_AUDIO_SAMPLE_RATE / 8));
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

    size_t space   = (e->pcm_len < PHRASE_MAX_SAMPLES) ? (PHRASE_MAX_SAMPLES - e->pcm_len) : 0;
    size_t to_copy = MIN(count, space);
    if (to_copy > 0) {
        memcpy(e->pcm_buf + e->pcm_len, samples, to_copy * sizeof(float));
        e->pcm_len += to_copy;
    }
    e->phrase_total_samples += (uint64_t)count;
    if (is_speech) {
        e->last_speech_total = e->phrase_total_samples;
    }
    g_mutex_unlock(&e->pcm_lock);
}

static char *sanitize_preview_text(const char *raw) {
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

static void find_speech_span(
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
        float r  = compute_audio_stats(pcm + pos, frame, &pk);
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

static size_t count_speech_ms(const float *pcm, size_t n, float min_rms) {
    const size_t frame = VOX_AUDIO_SAMPLE_RATE / 20;
    size_t active_frames = 0;
    for (size_t pos = 0; pos + frame <= n; pos += frame) {
        float pk = 0.0f;
        float r  = compute_audio_stats(pcm + pos, frame, &pk);
        if (r >= min_rms * 0.85f) active_frames++;
    }
    return active_frames * 50;
}

static char *run_gemma_preview_phrase(VoxPreviewEngine *e, const float *pcm, size_t n) {
    size_t speech_ms = count_speech_ms(pcm, n, e->min_rms);
    if (speech_ms < 200) return NULL;

    size_t sp0 = 0, sp1 = n;
    find_speech_span(pcm, n, e->min_rms, &sp0, &sp1);
    const size_t lead_pad  = VOX_AUDIO_SAMPLE_RATE * 10 / 100; /* 100 ms */
    const size_t trail_pad = VOX_AUDIO_SAMPLE_RATE * 14 / 100; /* 140 ms */
    size_t trim_start = (sp0 > lead_pad) ? (sp0 - lead_pad) : 0;
    size_t trim_end   = MIN(n, sp1 + trail_pad);
    if (trim_end <= trim_start + (VOX_AUDIO_SAMPLE_RATE / 5)) return NULL;

    const float *trimmed = pcm + trim_start;
    size_t       trim_n  = trim_end - trim_start;
    double       secs    = (double)trim_n / (double)VOX_AUDIO_SAMPLE_RATE;
    int          max_tok = CLAMP((int)(secs * 8.0) + 12, 16, 72);

    char *sys_prompt = rosie_llm_build_audio_preview_prompt(&e->cfg_copy, e->language);
    if (!sys_prompt) return NULL;

    atomic_bool cancel_flag = !atomic_load(&e->active);
    /* Pass &e->active inverted? rosie_gemma_generate_audio checks `is_preview` + g_preempt_preview
     * AND `cancel` (true = abort). Because `e->active` is true while running, we also hook
     * `g_preempt_preview` in gemma4_stop() so stop aborts within 1 token (~6 ms)!
     */
    char *raw = rosie_gemma_generate_audio(
        &e->cfg_copy,
        sys_prompt,
        NULL,
        trimmed,
        trim_n,
        0.0f,
        max_tok,
        &cancel_flag,
        true,
        NULL,
        NULL,
        NULL,
        NULL
    );
    free(sys_prompt);
    if (!raw) return NULL;

    g_autofree char *clean = sanitize_preview_text(raw);
    free(raw);
    if (!clean) return NULL;

    /* Guard against any accidental LLM refusal/chatter or prompt-meta echo on tiny clipped sounds. */
    g_autofree char *low = g_utf8_strdown(clean, -1);
    if (strstr(low, "no speech") || strstr(low, "cannot transcribe") ||
        strstr(low, "didn't hear") || strstr(low, "audio is silent") ||
        strstr(low, "nothing to transcribe") || strstr(low, "short audio clip") ||
        strstr(low, "domain spelling") || strstr(low, "active window") ||
        strstr(low, "prior sentence") || strstr(low, "output nothing")) {
        return NULL;
    }

    return vox_strip_whisper_hallucinations(clean, speech_ms < 600);
}

static GPtrArray *build_active_phrase_words(
    const GPtrArray        *prev_phrase,
    const char             *fresh_text,
    const float            *snapshot,
    size_t                  snap_len,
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

    guint lcp = 0;
    guint limit = prev_phrase ? MIN(prev_phrase->len, tokens->len) : 0;
    while (lcp < limit) {
        const StyledWord *pw = (const StyledWord *)g_ptr_array_index(prev_phrase, lcp);
        const char       *nt = (const char *)g_ptr_array_index(tokens, lcp);
        g_autofree char  *nk = normalize_word_key(nt);
        if (g_strcmp0(pw->norm, nk) != 0) break;
        lcp++;
    }

    for (guint i = 0; i < lcp; i++) {
        g_ptr_array_add(next, styled_word_clone(g_ptr_array_index(prev_phrase, i)));
    }

    size_t sp0 = 0, sp1 = snap_len;
    find_speech_span(snapshot, snap_len, e->min_rms, &sp0, &sp1);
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

            float u0 = measure_slice_u(snapshot + s0,             third > 0 ? third : wlen, e->gate_db, e->gain);
            float u1 = measure_slice_u(snapshot + s0 + third,     third > 0 ? third : wlen, e->gate_db, e->gain);
            float u2 = measure_slice_u(snapshot + s0 + third * 2, wlen - third * 2,         e->gate_db, e->gain);
            float u_pk = fmaxf(u0, fmaxf(u1, u2));

            StyledWord *sw = g_new0(StyledWord, 1);
            sw->text    = g_strdup(nt);
            sw->norm    = normalize_word_key(nt);
            sw->u_start = u0;
            sw->u_peak  = u_pk;
            sw->u_end   = u2;
            g_ptr_array_add(next, sw);
        }
        char_cursor += wchars;
    }
    return next;
}

static void serialize_preview(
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
        const StyledWord *w = (idx < committed->len)
            ? (const StyledWord *)g_ptr_array_index(committed, idx)
            : (const StyledWord *)g_ptr_array_index(active_phrase, idx - committed->len);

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

static gpointer preview_worker_thread(gpointer arg) {
    VoxPreviewEngine *e = (VoxPreviewEngine *)arg;
    if (!rosie_gemma_preload(&e->cfg_copy, true)) return NULL;

    g_autofree float *snapshot = g_new0(float, PHRASE_MAX_SAMPLES);
    g_autoptr(GPtrArray) committed     = g_ptr_array_new_with_free_func(styled_word_free);
    GPtrArray           *active_phrase = g_ptr_array_new_with_free_func(styled_word_free);
    g_autofree char     *last_written  = NULL;

    if (e->pause_buffer_path) {
        g_autofree char *prev_buf = vox_read_trimmed(e->pause_buffer_path);
        if (prev_buf) {
            g_auto(GStrv) raw = g_strsplit_set(prev_buf, " \t\n\r", -1);
            for (size_t i = 0; raw && raw[i]; i++) {
                if (!*raw[i]) continue;
                StyledWord *sw = g_new0(StyledWord, 1);
                sw->text    = g_strdup(raw[i]);
                sw->norm    = normalize_word_key(raw[i]);
                sw->u_start = 0.45f;
                sw->u_peak  = 0.45f;
                sw->u_end   = 0.45f;
                g_ptr_array_add(committed, sw);
            }
        }
    }

    while (atomic_load(&e->active)) {
        gint64 end_time = g_get_monotonic_time() + (gint64)e->interval_ms * 1000LL;
        g_mutex_lock(&e->wake_lock);
        while (atomic_load(&e->active)) {
            if (!g_cond_wait_until(&e->wake_cond, &e->wake_lock, end_time)) break;
        }
        g_mutex_unlock(&e->wake_lock);

        if (!atomic_load(&e->active)) break;

        size_t n = 0;
        bool   should_commit_phrase = false;

        g_mutex_lock(&e->pcm_lock);
        bool pause_reached     = e->phrase_has_speech && (e->silence_tail_samples >= PAUSE_COMMIT_SAMPLES);
        bool buf_full          = e->phrase_has_speech && (e->pcm_len >= PHRASE_MAX_SAMPLES);
        bool has_unseen_speech = (e->last_speech_total > e->last_inferred_speech_total);

        if (pause_reached || buf_full) {
            if (has_unseen_speech && e->pcm_len >= PHRASE_MIN_SAMPLES) {
                n = e->pcm_len;
                memcpy(snapshot, e->pcm_buf, n * sizeof(float));
            }
            e->pcm_len                    = 0;
            e->silence_tail_samples       = 0;
            e->phrase_has_speech          = false;
            e->phrase_total_samples       = 0;
            e->last_speech_total          = 0;
            e->last_inferred_total        = 0;
            e->last_inferred_speech_total = 0;
            should_commit_phrase          = true;
        } else if (e->phrase_has_speech &&
                   has_unseen_speech &&
                   e->pcm_len >= PHRASE_MIN_SAMPLES &&
                   e->phrase_total_samples >= e->last_inferred_total + PHRASE_MIN_DELTA) {
            n = e->pcm_len;
            memcpy(snapshot, e->pcm_buf, n * sizeof(float));
            e->last_inferred_total        = e->phrase_total_samples;
            e->last_inferred_speech_total = e->last_speech_total;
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

        g_autofree char *fresh = run_gemma_preview_phrase(e, snapshot, n);
        if (!atomic_load(&e->active)) break;

        if (fresh) {
            GPtrArray *next_phrase = build_active_phrase_words(
                active_phrase, fresh, snapshot, n, e
            );
            g_ptr_array_unref(active_phrase);
            active_phrase = next_phrase;
        }

        if (should_commit_phrase && active_phrase->len > 0) {
            for (guint i = 0; i < active_phrase->len; i++) {
                g_ptr_array_add(committed, styled_word_clone(g_ptr_array_index(active_phrase, i)));
            }
            g_ptr_array_set_size(active_phrase, 0);
        }

        g_autoptr(GString) plain = g_string_new(NULL);
        g_autofree char   *json  = NULL;
        serialize_preview(committed, active_phrase, plain, &json);

        if (plain->len > 0 && g_strcmp0(plain->str, last_written) != 0 && atomic_load(&e->active)) {
            g_free(last_written);
            last_written = g_strdup(plain->str);
            vox_write_atomic(e->output_path, plain->str);
            if (json && e->json_path) {
                vox_write_atomic(e->json_path, json);
            }
        }
    }

    g_ptr_array_unref(active_phrase);
    return NULL;
}

static VoxPreviewEngine *gemma4_preview_create(void) {
    VoxPreviewEngine *e = g_new0(VoxPreviewEngine, 1);
    e->pcm_buf = g_new0(float, PHRASE_MAX_SAMPLES);
    g_mutex_init(&e->pcm_lock);
    g_mutex_init(&e->wake_lock);
    g_cond_init(&e->wake_cond);
    atomic_init(&e->active, false);
    return e;
}

static void gemma4_preview_stop(VoxPreviewEngine *e) {
    if (!e) return;
    if (!atomic_exchange(&e->active, false)) return;

    /* Preempt any in-flight Gemma 4 preview decode on the very next token (~6 ms!). */
    rosie_gemma_set_preempt_preview(true);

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
    rosie_gemma_set_preempt_preview(false);
}

static void gemma4_preview_start_impl(
    VoxPreviewEngine *e,
    const VoxConfig  *cfg,
    const VoxPaths   *paths,
    bool              external_audio
) {
    if (!e || !cfg || !paths || !cfg->preview_enabled) return;
    if (!external_audio && g_strcmp0(vox_audio_backend()->name, "none") == 0) return;

    gemma4_preview_stop(e);

    vox_config_clear(&e->cfg_copy);
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&e->cfg_copy, cfg_path, NULL, NULL);

    g_free(e->output_path);
    g_free(e->json_path);
    g_free(e->pause_buffer_path);
    g_free(e->language);

    e->output_path       = g_strdup(paths->live_preview);
    e->json_path         = g_strdup(paths->live_preview_json);
    e->pause_buffer_path = g_strdup(paths->pause_buffer);
    e->language          = vox_active_language(paths, cfg);
    e->interval_ms       = CLAMP(cfg->preview_interval_ms, 250, 3000);
    e->gate_db           = CLAMP(cfg->audio_noise_gate_db, -70.0, -10.0);
    e->gain              = CLAMP(cfg->audio_gain, 0.2, 4.0);
    e->min_rms           = (float)pow(10.0, e->gate_db / 20.0);
    e->min_peak          = e->min_rms * 2.2f;

    g_mutex_lock(&e->pcm_lock);
    e->pcm_len                    = 0;
    e->silence_tail_samples       = 0;
    e->phrase_has_speech          = false;
    e->phrase_total_samples       = 0;
    e->last_speech_total          = 0;
    e->last_inferred_total        = 0;
    e->last_inferred_speech_total = 0;
    g_mutex_unlock(&e->pcm_lock);

    rosie_gemma_set_preempt_preview(false);
    atomic_store(&e->active, true);

    if (!external_audio) {
        e->audio = vox_audio_backend()->start(on_audio_samples, e);
        if (!e->audio) {
            atomic_store(&e->active, false);
            return;
        }
    }

    e->worker = g_thread_new("rosie-gemma-prev", preview_worker_thread, e);
}

static void gemma4_preview_start(VoxPreviewEngine *e, const VoxConfig *cfg, const VoxPaths *paths) {
    gemma4_preview_start_impl(e, cfg, paths, false);
}

static void gemma4_preview_start_external(VoxPreviewEngine *e, const VoxConfig *cfg, const VoxPaths *paths) {
    gemma4_preview_start_impl(e, cfg, paths, true);
}

static void gemma4_preview_feed_pcm(VoxPreviewEngine *e, const float *samples, size_t count) {
    on_audio_samples(samples, count, e);
}

static void gemma4_preview_destroy(VoxPreviewEngine *e) {
    if (!e) return;
    gemma4_preview_stop(e);
    vox_config_clear(&e->cfg_copy);
    g_free(e->pcm_buf);
    g_free(e->output_path);
    g_free(e->json_path);
    g_free(e->pause_buffer_path);
    g_free(e->language);
    g_mutex_clear(&e->pcm_lock);
    g_mutex_clear(&e->wake_lock);
    g_cond_clear(&e->wake_cond);
    g_free(e);
}

static bool gemma4_preview_check_health(const VoxConfig *cfg, char *detail_out, size_t detail_cap) {
    if (!cfg->preview_enabled) {
        snprintf(detail_out, detail_cap, "disabled in config.toml ([preview] enabled = false)");
        return true;
    }
    return rosie_gemma_audio_available(cfg, detail_out, detail_cap);
}

static const VoxPreviewBackend kGemma4PreviewBackend = {
    .name           = "gemma4",
    .create         = gemma4_preview_create,
    .start          = gemma4_preview_start,
    .start_external = gemma4_preview_start_external,
    .feed_pcm       = gemma4_preview_feed_pcm,
    .stop           = gemma4_preview_stop,
    .destroy        = gemma4_preview_destroy,
    .check_health   = gemma4_preview_check_health,
};

const VoxPreviewBackend *vox_preview_backend(void) {
    return &kGemma4PreviewBackend;
}
