/* Local whisper.cpp live-caption preview backend (PREVIEW_BACKEND=whispercpp).
 *
 * Streaming stability + real vocal energy architecture:
 *  - Separates IMMUTABLE `committed[]` words from the short active phrase `pcm_buf`:
 *      1. Only commits a phrase on a TRUE breath pause (>= 750 ms below noise_gate_db)
 *         or when the 9-second phrase cap is reached — never mid-word on consonant gaps.
 *      2. Within the active phrase, maps each word to its proportional slice of the ACTUAL
 *         spoken speech span [first_speech .. last_speech] (ignoring trailing silence!),
 *         blending RMS + peak dB across [noise_gate_db .. -1.5 dB] so whispers stay tiny,
 *         normal speech sits in the middle, and yelling hits 1.0 (38px extra-bold!).
 *      3. Locks each confirmed prefix word's text and vocal envelope via strict LCP so
 *         earlier words NEVER flicker, then writes structured JSON (`live_preview.json`)
 *         for the 60 FPS PangoCairo spring caption renderer.
 */
#include "preview.h"

#include "audio/audio.h"

#include <ggml-backend.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <whisper.h>

#define PHRASE_MAX_SAMPLES    (VOX_AUDIO_SAMPLE_RATE * 9)
#define PHRASE_MIN_SAMPLES    (VOX_AUDIO_SAMPLE_RATE * 45 / 100)
#define PHRASE_MIN_DELTA      (VOX_AUDIO_SAMPLE_RATE / 4)
/* True breath pause (750 ms) — never chops mid-word on normal syllable/consonant gaps! */
#define PAUSE_COMMIT_SAMPLES  (VOX_AUDIO_SAMPLE_RATE * 75 / 100)
#define PREVIEW_NO_SPEECH_MAX 0.50f
/* Realistic desk-mic shout ceiling (-6.0 dB) so whispers (~0.1), normal speech (~0.45),
 * and loud shouting (~0.95-1.0) map cleanly across the full dynamic range without mic clipping.
 */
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
    size_t                  silence_tail_samples;
    bool                    phrase_has_speech;
    uint64_t                phrase_total_samples;
    uint64_t                last_speech_total;
    uint64_t                last_inferred_total;
    uint64_t                last_inferred_speech_total;

    char                   *model_path;
    char                   *output_path;
    char                   *json_path;
    char                   *pause_buffer_path;
    char                   *language;
    VoxExpressiveMode       expressive;
    int                     interval_ms;
    int                     threads;
    bool                    use_gpu;
    double                  gate_db;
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

/* Measure perceptual loudness [0.0..1.0] of an audio slice, blending RMS and peak dB
 * across [gate_db .. -1.5 dB] so soft whispers (~0.1), normal speech (~0.45), and
 * loud yelling (~1.0) separate cleanly across the full dynamic range.
 */
static float measure_slice_u(const float *buf, size_t n, double gate_db, double gain) {
    if (!buf || n == 0) return 0.42f;
    float peak = 0.0f;
    float rms  = compute_audio_stats(buf, n, &peak);
    double rms_db  = 20.0 * log10((double)rms  + 1e-6);
    double peak_db = 20.0 * log10((double)peak + 1e-6);
    /* Blend 60% RMS + 40% peak so explosive emphasis/yelling registers sharply. */
    double eff_db  = 0.60 * rms_db + 0.40 * (peak_db - 4.0);
    double span    = fmax(12.0, YELL_CEILING_DB - gate_db);
    return (float)CLAMP(((eff_db - gate_db) / span) * gain, 0.0, 1.0);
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

/* Reject common Whisper silence hallucinations when total spoken audio is tiny. */
static bool is_silence_hallucination(const char *text, size_t speech_ms) {
    if (speech_ms >= 500) return false;
    g_autofree char *low = g_utf8_strdown(text, -1);
    g_strstrip(low);
    static const char *const kHalluc[] = {
        "thank you", "thank you.", "thanks for watching", "thanks for watching.",
        "you", "you.", "bye", "bye.", "bye-bye.", "i am", "i am.", "i'm", "mbc",
        "subtitles by", "amara.org"
    };
    for (size_t i = 0; i < G_N_ELEMENTS(kHalluc); i++) {
        if (g_strcmp0(low, kHalluc[i]) == 0) return true;
    }
    return false;
}

/* Strip 1..3-word loops (>= 3 repeats) AND 4..6-word phrase hallucinations (>= 2 repeats)
 * such as "the end of the day is the end of the day".
 */
static char *strip_repetition_loops(const char *text) {
    if (!text || !*text) return NULL;
    g_auto(GStrv) raw = g_strsplit_set(text, " \t\n\r", -1);
    g_autoptr(GPtrArray) words = g_ptr_array_new();
    g_autoptr(GPtrArray) norms = g_ptr_array_new_with_free_func(g_free);

    for (size_t i = 0; raw && raw[i]; i++) {
        if (!*raw[i]) continue;
        g_ptr_array_add(words, raw[i]);
        g_ptr_array_add(norms, normalize_word_key(raw[i]));
    }
    if (words->len == 0) return NULL;

    guint keep_len = words->len;
    for (guint n = 1; n <= 6; n++) {
        guint min_reps = (n <= 3) ? 3 : 2;
        for (guint i = 0; i + n * min_reps <= keep_len; i++) {
            bool matched = true;
            for (guint r = 1; r < min_reps && matched; r++) {
                for (guint k = 0; k < n; k++) {
                    const char *a = (const char *)g_ptr_array_index(norms, i + k);
                    const char *b = (const char *)g_ptr_array_index(norms, i + r * n + k);
                    if (!*a || g_strcmp0(a, b) != 0) {
                        matched = false;
                        break;
                    }
                }
            }
            if (matched) {
                keep_len = (i == 0) ? 0 : (i + n);
                break;
            }
        }
    }

    if (keep_len == 0) return NULL;
    g_autoptr(GString) out = g_string_new(NULL);
    for (guint i = 0; i < keep_len; i++) {
        if (i > 0) g_string_append_c(out, ' ');
        g_string_append(out, (const char *)g_ptr_array_index(words, i));
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

/* Locate active speech boundaries [start_out, end_out] using 50 ms frames. */
static void find_speech_span(
    const float *pcm,
    size_t       n,
    float        min_rms,
    size_t      *start_out,
    size_t      *end_out
) {
    const size_t frame = VOX_AUDIO_SAMPLE_RATE / 20; /* 50 ms = 800 samples */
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

/* Count milliseconds of audio above the noise gate inside pcm[0..n). */
static size_t count_speech_ms(const float *pcm, size_t n, float min_rms) {
    const size_t frame = VOX_AUDIO_SAMPLE_RATE / 20; /* 50 ms */
    size_t active_frames = 0;
    for (size_t pos = 0; pos + frame <= n; pos += frame) {
        float pk = 0.0f;
        float r  = compute_audio_stats(pcm + pos, frame, &pk);
        if (r >= min_rms * 0.85f) active_frames++;
    }
    return active_frames * 50;
}

static char *run_whisper_phrase(VoxPreviewEngine *e, const float *pcm, size_t n, int n_threads) {
    size_t speech_ms = count_speech_ms(pcm, n, e->min_rms);
    if (speech_ms < 200) return NULL;

    /* Trim leading/trailing dead silence before Whisper sees it! Feeding 750ms+ of trailing
     * silence at the end of a phrase is what causes Whisper to invent trailing hallucinations.
     */
    size_t sp0 = 0, sp1 = n;
    find_speech_span(pcm, n, e->min_rms, &sp0, &sp1);
    const size_t lead_pad  = VOX_AUDIO_SAMPLE_RATE * 8 / 100;  /*  80 ms */
    const size_t trail_pad = VOX_AUDIO_SAMPLE_RATE * 12 / 100; /* 120 ms */
    size_t trim_start = (sp0 > lead_pad) ? (sp0 - lead_pad) : 0;
    size_t trim_end   = MIN(n, sp1 + trail_pad);
    if (trim_end <= trim_start + (VOX_AUDIO_SAMPLE_RATE / 5)) return NULL;

    const float *trimmed = pcm + trim_start;
    size_t       trim_n  = trim_end - trim_start;
    double       secs    = (double)trim_n / (double)VOX_AUDIO_SAMPLE_RATE;

    struct whisper_full_params wparams = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    wparams.n_threads        = n_threads;
    /* CRITICAL: Always keep audio_ctx = 0 (full 1500 encoder context). Truncating audio_ctx
     * on Whisper v3 / large-v3-turbo corrupts positional embeddings and causes severe
     * repetition loops ("I am, I am, I am...") and mid-sentence truncation on small!
     */
    wparams.audio_ctx        = 0;
    wparams.max_tokens       = CLAMP((int)(secs * 8.0) + 12, 16, 96);
    wparams.language         = (e->language && *e->language) ? e->language : "auto";
    wparams.detect_language  = false;
    wparams.translate        = false;
    wparams.no_context       = true;
    wparams.no_timestamps    = true;
    wparams.single_segment   = true;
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

    if (whisper_full(e->ctx, wparams, trimmed, (int)trim_n) != 0) return NULL;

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
    g_autofree char *deduped = strip_repetition_loops(fresh->str);
    if (!deduped || is_silence_hallucination(deduped, speech_ms)) return NULL;
    return g_steal_pointer(&deduped);
}

/* Reconcile fresh Whisper words against prev_phrase via strict LCP.
 * Unchanged prefix words keep their locked vocal envelope; brand-new words sample their
 * exact proportional slice of the phrase's 50ms speech-energy timeline!
 */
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

    /* Map new words proportionally across the ACTUAL spoken span [sp0..sp1] (zero silence lag!). */
    size_t sp0 = 0, sp1 = snap_len;
    find_speech_span(snapshot, snap_len, e->min_rms, &sp0, &sp1);
    size_t sp_len = (sp1 > sp0) ? (sp1 - sp0) : 1;

    /* Weight each word's slice by its character count so longer words span more audio time. */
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
            if (s1 <= s0 + 160) {
                s1 = MIN(sp1, s0 + 800);
            }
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

/* Serialize committed[] + active_phrase[] to both plain UTF-8 and structured JSON. */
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
    if (!ensure_model_loaded(e)) return NULL;

    g_autofree float *snapshot = g_new0(float, PHRASE_MAX_SAMPLES);
    g_autoptr(GPtrArray) committed     = g_ptr_array_new_with_free_func(styled_word_free);
    GPtrArray           *active_phrase = g_ptr_array_new_with_free_func(styled_word_free);
    g_autofree char     *last_written  = NULL;

    /* Seamless pause-resume: seed committed[] with previously buffered words so resuming
     * after double-tap Right Ctrl appends directly onto your prior text instead of wiping!
     */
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

    int n_threads = e->threads > 0 ? e->threads : CLAMP((int)g_get_num_processors() / 2, 2, 6);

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
        bool pause_reached = e->phrase_has_speech && (e->silence_tail_samples >= PAUSE_COMMIT_SAMPLES);
        bool buf_full      = e->phrase_has_speech && (e->pcm_len >= PHRASE_MAX_SAMPLES);
        bool has_unseen_speech = (e->last_speech_total > e->last_inferred_speech_total);

        if (pause_reached || buf_full) {
            /* Only re-run Whisper on commit if new speech actually arrived since the last pass!
             * Otherwise commit active_phrase directly (0 ms latency, zero trailing-silence hallucination).
             */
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

        g_autofree char *fresh = run_whisper_phrase(e, snapshot, n, n_threads);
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
    g_free(e->json_path);
    g_free(e->pause_buffer_path);
    g_free(e->language);
    e->model_path        = g_steal_pointer(&mpath);
    e->output_path       = g_strdup(paths->live_preview);
    e->json_path         = g_strdup(paths->live_preview_json);
    e->pause_buffer_path = g_strdup(paths->pause_buffer);
    /* Respect the active primary/secondary language so live preview never drifts or translates! */
    e->language          = vox_active_language(paths, cfg);
    fprintf(stderr, "voxglow: live preview start (lang=%s, model=%s)\n",
            e->language ? e->language : "auto",
            cfg->preview_model ? cfg->preview_model : "default");
    fflush(stderr);
    e->expressive  = cfg->preview_expressive;
    e->interval_ms = cfg->preview_interval_ms;
    e->threads     = cfg->preview_threads;
    e->use_gpu     = cfg->preview_use_gpu;
    e->gate_db     = cfg->audio_noise_gate_db;
    e->gain        = cfg->audio_gain;
    e->min_rms     = (float)pow(10.0, cfg->audio_noise_gate_db / 20.0);
    e->min_peak    = fmaxf(e->min_rms * 2.8f, 0.03f);

    g_mutex_lock(&e->pcm_lock);
    e->pcm_len                    = 0;
    e->silence_tail_samples       = 0;
    e->phrase_has_speech          = false;
    e->phrase_total_samples       = 0;
    e->last_speech_total          = 0;
    e->last_inferred_total        = 0;
    e->last_inferred_speech_total = 0;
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
    g_free(e->json_path);
    g_free(e->pause_buffer_path);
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
