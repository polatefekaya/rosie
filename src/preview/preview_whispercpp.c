/* Local whisper.cpp live-caption preview backend (PREVIEW_BACKEND=whispercpp).
 *
 * Design notes (C17 + GLib):
 *  - Loads the configured preview model lazily on first recording so daemon startup stays instant
 *    and idle memory stays low until you actually dictate.
 *  - Captures 16 kHz mono PCM through the pluggable VoxAudioBackend (PipeWire or PulseAudio)
 *    into a mutex-protected rolling buffer (up to 16 seconds, ~1 MB RAM).
 *  - Every cfg->preview_interval_ms, copies the buffer snapshot, releases the lock immediately,
 *    and runs greedy Whisper inference on a background worker thread, writing live words
 *    atomically to paths->live_preview.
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
/* Minimum fresh samples (~0.25s) before re-running inference so we don't waste GPU on pauses. */
#define PREVIEW_MIN_DELTA     (VOX_AUDIO_SAMPLE_RATE / 4)
#define PREVIEW_NO_SPEECH_MAX 0.50f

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
    uint64_t                total_samples;       /* monotonic count — never stalls when ring fills! */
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

/* Resolve either a short model name ("tiny", "base", "small") or an absolute path. */
static char *resolve_model_path(const char *spec) {
    if (!spec || !*spec) return NULL;
    if (g_path_is_absolute(spec)) {
        return g_strdup(spec);
    }
    const char *data_dir = g_get_user_data_dir();
    /* Try ~/.local/share/voxtype/models/ggml-<name>.bin first (shared with Voxtype). */
    g_autofree char *fname = g_str_has_suffix(spec, ".bin")
        ? g_strdup(spec)
        : g_strdup_printf("ggml-%s.bin", spec);
    char *voxtype_path = g_build_filename(data_dir, "voxtype", "models", fname, NULL);
    if (g_file_test(voxtype_path, G_FILE_TEST_EXISTS)) {
        return voxtype_path;
    }
    g_free(voxtype_path);

    /* Fallback: ~/.local/share/voxglow/models/ggml-<name>.bin */
    return g_build_filename(data_dir, "voxglow", "models", fname, NULL);
}

/* Audio capture thread callback: append new samples into the rolling 16s buffer. */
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
        /* Slide buffer left so we always hold the freshest 12 seconds of speech. */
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

/* Sanitize raw Whisper BPE segment bytes into guaranteed valid, printable UTF-8.
 * Returns NULL if the segment is noise, control chars, or contains invalid UTF-8/replacement glyphs.
 */
static char *sanitize_preview_segment(const char *raw) {
    if (!raw || !*raw) return NULL;

    /* If Whisper emitted a split/broken multi-byte UTF-8 BPE token, repair safely and drop U+FFFD. */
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

static void ensure_ggml_loaded(void) {
    /* Arch/CachyOS packages libggml with GGML_BACKEND_DL=ON (dynamic backend plugins
     * under /usr/lib/ggml). Register backends once before querying devices or loading models.
     */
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
    if (ggml_backend_dev_count() == 0) {
        return false;
    }

    /* Safety guard: when use_gpu = true, never silently fall back to CPU-only inference
     * (running whisper-small on CPU every 500ms spikes CPU usage and stutters the desktop).
     */
    if (e->use_gpu && !find_gpu_device()) {
        return false;
    }

    struct whisper_context_params cparams = whisper_context_default_params();
    cparams.use_gpu    = e->use_gpu;
    cparams.flash_attn = e->use_gpu;

    e->ctx = whisper_init_from_file_with_params(e->model_path, cparams);
    if (!e->ctx) return false;

    e->loaded_model_path = g_strdup(e->model_path);
    e->loaded_use_gpu    = e->use_gpu;
    return true;
}

/* Convert a slice of 16 kHz mono float PCM into normalized vocal intensity [0.0, 1.0]. */
static float slice_intensity(
    const float *pcm,
    size_t       pcm_len,
    size_t       s0,
    size_t       s1,
    double       gate_db,
    double       ceil_db,
    double       gain
) {
    if (!pcm || pcm_len == 0) return 0.35f;
    if (s0 >= pcm_len) s0 = pcm_len - 1;
    if (s1 > pcm_len)  s1 = pcm_len;
    if (s1 <= s0 + 64) {
        size_t half = 640; /* 40 ms half-window around instantaneous token timestamp */
        s0 = (s0 > half) ? (s0 - half) : 0;
        s1 = MIN(pcm_len, s0 + half * 2);
    }
    float peak = 0.0f;
    float rms  = compute_audio_stats(pcm + s0, s1 - s0, &peak);
    double db  = 20.0 * log10((double)rms + 1e-6);
    double span = fmax(6.0, ceil_db - gate_db);
    double norm = CLAMP(((db - gate_db) / span) * gain, 0.0, 1.0);
    return (float)norm;
}

typedef struct {
    gunichar ch;
    float    u;
} ExprChar;

/* Build both plain UTF-8 text and smooth volume-expressive Pango markup from Whisper tokens. */
static void build_expressive_preview(
    const VoxPreviewEngine *e,
    const float            *snapshot,
    size_t                  snap_len,
    GString                *plain_out,
    GString                *markup_out
) {
    whisper_token eot = whisper_token_eot(e->ctx);
    int n_seg = whisper_full_n_segments(e->ctx);

    /* Step 1: Collect raw token bytes + per-byte audio intensity (keeps split UTF-8 intact). */
    g_autoptr(GString) raw_bytes = g_string_new(NULL);
    g_autoptr(GArray)  byte_u    = g_array_new(FALSE, FALSE, sizeof(float));

    for (int i = 0; i < n_seg; i++) {
        if (whisper_full_get_segment_no_speech_prob(e->ctx, i) >= PREVIEW_NO_SPEECH_MAX) {
            continue;
        }
        /* Reject whole-segment non-speech bracket markers like [BLANK_AUDIO] or (music). */
        g_autofree char *seg_clean = sanitize_preview_segment(whisper_full_get_segment_text(e->ctx, i));
        if (!seg_clean) continue;

        int n_tok = whisper_full_n_tokens(e->ctx, i);
        for (int j = 0; j < n_tok; j++) {
            whisper_token_data td = whisper_full_get_token_data(e->ctx, i, j);
            if (td.id >= eot) continue;

            const char *tok = whisper_full_get_token_text(e->ctx, i, j);
            if (!tok || !*tok) continue;
            size_t tlen = strlen(tok);

            /* Token timestamps are in 10 ms units (160 samples @ 16 kHz). */
            size_t s0 = (td.t0 > 0) ? (size_t)td.t0 * 160ULL : 0;
            size_t s1 = (td.t1 > td.t0) ? (size_t)td.t1 * 160ULL : s0;

            for (size_t k = 0; k < tlen; k++) {
                size_t cs0 = s0 + ((s1 > s0) ? ((s1 - s0) * k) / tlen : 0);
                size_t cs1 = s0 + ((s1 > s0) ? ((s1 - s0) * (k + 1)) / tlen : 0);
                float u = slice_intensity(snapshot, snap_len, cs0, cs1,
                                          e->gate_db, e->ceil_db, e->gain);
                g_string_append_c(raw_bytes, tok[k]);
                g_array_append_val(byte_u, u);
            }
        }
    }

    if (raw_bytes->len == 0) return;

    /* Step 2: Decode complete valid UTF-8 characters (handles multi-byte Turkish glyphs cleanly). */
    g_autoptr(GArray) chars = g_array_new(FALSE, FALSE, sizeof(ExprChar));
    const char *base = raw_bytes->str;
    const char *end  = base + raw_bytes->len;
    const char *p    = base;
    bool has_alnum   = false;

    while (p < end) {
        gunichar ch = g_utf8_get_char_validated(p, (gssize)(end - p));
        if (ch == (gunichar)-1 || ch == (gunichar)-2) {
            p++;
            continue;
        }
        const char *next = g_utf8_next_char(p);
        size_t idx = (size_t)(p - base);
        float u = (idx < byte_u->len) ? g_array_index(byte_u, float, idx) : 0.4f;
        p = next;

        if (ch == 0xFFFD || g_unichar_iscntrl(ch)) continue;
        if (g_unichar_isalnum(ch)) has_alnum = true;
        ExprChar ec = { .ch = ch, .u = u };
        g_array_append_val(chars, ec);
    }

    if (!has_alnum || chars->len == 0) return;

    /* Trim leading & trailing whitespace. */
    guint start = 0;
    while (start < chars->len && g_unichar_isspace(g_array_index(chars, ExprChar, start).ch)) {
        start++;
    }
    guint stop = chars->len;
    while (stop > start && g_unichar_isspace(g_array_index(chars, ExprChar, stop - 1).ch)) {
        stop--;
    }
    if (stop <= start) return;

    /* Step 3: Smooth intensity into an organic wave ("char") or per-word weight ("word"). */
    guint count = stop - start;
    ExprChar *arr = &g_array_index(chars, ExprChar, start);

    if (e->expressive == VOX_EXPR_CHAR) {
        g_autofree float *tmp = g_new0(float, count);
        for (int pass = 0; pass < 2; pass++) {
            for (guint i = 0; i < count; i++) {
                float prev = (i > 0) ? arr[i - 1].u : arr[i].u;
                float curr = arr[i].u;
                float next = (i + 1 < count) ? arr[i + 1].u : arr[i].u;
                tmp[i] = 0.25f * prev + 0.50f * curr + 0.25f * next;
            }
            for (guint i = 0; i < count; i++) arr[i].u = tmp[i];
        }
    } else if (e->expressive == VOX_EXPR_WORD) {
        guint i = 0;
        while (i < count) {
            while (i < count && g_unichar_isspace(arr[i].ch)) i++;
            guint w0 = i;
            float sum = 0.0f;
            while (i < count && !g_unichar_isspace(arr[i].ch)) {
                sum += arr[i].u;
                i++;
            }
            if (i > w0) {
                float avg = sum / (float)(i - w0);
                for (guint k = w0; k < i; k++) arr[k].u = avg;
            }
        }
    }

    /* Step 4: Emit plain UTF-8 + compact Pango markup (merging identical adjacent spans). */
    int cur_size   = -1;
    int cur_weight = -1;
    char utf8_buf[8];

    for (guint i = 0; i < count; i++) {
        int nbytes = g_unichar_to_utf8(arr[i].ch, utf8_buf);
        utf8_buf[nbytes] = '\0';
        g_string_append_len(plain_out, utf8_buf, nbytes);

        if (e->expressive == VOX_EXPR_OFF) continue;

        /* Map normalized volume [0, 1] -> 11.5pt..20.5pt (quantized to 0.5pt steps) + weight. */
        float u = CLAMP(arr[i].u, 0.0f, 1.0f);
        double pt = 11.5 + 9.0 * pow((double)u, 0.85);
        int size_pango = ((int)lrint(pt * 2.0)) * 512; /* 512 = 0.5 pt in Pango units */
        int weight = (u >= 0.82f) ? 700 : ((u >= 0.58f) ? 600 : ((u >= 0.28f) ? 500 : 400));

        if (g_unichar_isspace(arr[i].ch)) {
            if (cur_size != -1) {
                g_string_append(markup_out, "</span>");
                cur_size = -1;
                cur_weight = -1;
            }
            g_string_append_c(markup_out, ' ');
            continue;
        }

        if (size_pango != cur_size || weight != cur_weight) {
            if (cur_size != -1) g_string_append(markup_out, "</span>");
            g_string_append_printf(markup_out, "<span size=\"%d\" weight=\"%d\">", size_pango, weight);
            cur_size   = size_pango;
            cur_weight = weight;
        }
        g_autofree char *esc = g_markup_escape_text(utf8_buf, nbytes);
        g_string_append(markup_out, esc);
    }

    if (cur_size != -1) {
        g_string_append(markup_out, "</span>");
    }
}

static gpointer preview_worker_thread(gpointer arg) {
    VoxPreviewEngine *e = (VoxPreviewEngine *)arg;
    if (!ensure_model_loaded(e)) {
        return NULL;
    }

    g_autofree float *snapshot = g_new0(float, PREVIEW_MAX_SAMPLES);
    int n_threads = e->threads > 0 ? e->threads : CLAMP((int)g_get_num_processors() / 2, 2, 6);

    while (atomic_load(&e->active)) {
        /* Sleep until next interval OR immediate wakeup from stop(). */
        gint64 end_time = g_get_monotonic_time() + (gint64)e->interval_ms * 1000LL;
        g_mutex_lock(&e->wake_lock);
        while (atomic_load(&e->active)) {
            if (!g_cond_wait_until(&e->wake_cond, &e->wake_lock, end_time)) {
                break; /* Interval elapsed */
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

        /* Check voice activity strictly on the newest ~0.5s slice so pausing immediately
         * stops re-running Whisper on silent/room-noise frames.
         */
        size_t tail_n = (size_t)MIN((uint64_t)n, MAX(delta, (uint64_t)(VOX_AUDIO_SAMPLE_RATE / 2)));
        float tail_peak = 0.0f;
        float tail_rms  = compute_audio_stats(snapshot + (n - tail_n), tail_n, &tail_peak);
        if (tail_rms < e->min_rms || tail_peak < e->min_peak) continue;

        /* Shrink encoder audio_ctx proportionally to clip duration (4-6x faster on short clips). */
        int audio_ctx = (int)((n * 1500ULL) / (VOX_AUDIO_SAMPLE_RATE * 30ULL)) + 128;
        audio_ctx = CLAMP(audio_ctx, 256, 1500);

        struct whisper_full_params wparams = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        wparams.n_threads        = n_threads;
        wparams.audio_ctx        = audio_ctx;
        wparams.language         = (e->language && *e->language) ? e->language : "auto";
        wparams.translate        = false;
        wparams.no_context       = true;
        wparams.no_timestamps    = (e->expressive == VOX_EXPR_OFF);
        wparams.token_timestamps = (e->expressive != VOX_EXPR_OFF);
        wparams.single_segment   = false;
        wparams.print_special    = false;
        wparams.print_progress   = false;
        wparams.print_realtime   = false;
        wparams.print_timestamps = false;
        wparams.suppress_blank   = true;
        wparams.suppress_nst     = true;
        wparams.temperature      = 0.0f;
        wparams.temperature_inc  = 0.0f; /* disable high-temp fallback gibberish on pauses */
        wparams.entropy_thold    = 2.0f; /* reject repetitive hallucination loops */
        wparams.logprob_thold    = -0.8f;
        wparams.no_speech_thold  = PREVIEW_NO_SPEECH_MAX;
        wparams.initial_prompt   = NULL;

        if (whisper_full(e->ctx, wparams, snapshot, (int)n) != 0) {
            continue;
        }
        if (!atomic_load(&e->active)) break;

        g_autoptr(GString) text   = g_string_new(NULL);
        g_autoptr(GString) markup = g_string_new(NULL);
        if (e->expressive != VOX_EXPR_OFF) {
            build_expressive_preview(e, snapshot, n, text, markup);
        } else {
            int n_seg = whisper_full_n_segments(e->ctx);
            for (int i = 0; i < n_seg; i++) {
                if (whisper_full_get_segment_no_speech_prob(e->ctx, i) >= PREVIEW_NO_SPEECH_MAX) {
                    continue;
                }
                g_autofree char *clean = sanitize_preview_segment(whisper_full_get_segment_text(e->ctx, i));
                if (!clean) continue;
                if (text->len > 0) g_string_append_c(text, ' ');
                g_string_append(text, clean);
            }
        }

        if (text->len > 0 && atomic_load(&e->active)) {
            vox_write_atomic(e->output_path, text->str);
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
    if (!atomic_exchange(&e->active, false)) {
        return;
    }

    /* Stop mic capture immediately so the device is released the instant recording stops. */
    if (e->audio) {
        vox_audio_backend()->stop(e->audio);
        e->audio = NULL;
    }

    /* Wake worker thread immediately and join cleanly. */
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
    if (!mpath || !g_file_test(mpath, G_FILE_TEST_EXISTS)) {
        return;
    }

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
