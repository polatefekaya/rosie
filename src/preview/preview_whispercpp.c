/* Local whisper.cpp live-caption preview backend (PREVIEW_BACKEND=whispercpp).
 *
 * Uses shared `preview_common.h` phrase-commit + strict LCP stability + vocal loudness mapping.
 */
#include "preview.h"

#include "hallucination.h"
#include "preview_common.h"
#include "whisper_ctx.h"

#include <stdio.h>
#include <string.h>
#include <whisper.h>

#define WHISPER_PHRASE_MAX_SAMPLES (VOX_AUDIO_SAMPLE_RATE * 9)
#define WHISPER_PHRASE_MIN_SAMPLES (VOX_AUDIO_SAMPLE_RATE * 45 / 100)
#define WHISPER_PHRASE_MIN_DELTA   (VOX_AUDIO_SAMPLE_RATE / 4)
#define PREVIEW_NO_SPEECH_MAX      0.50f

struct VoxPreviewEngine {
    PreviewCommon     base;
    char             *model_path;
    VoxExpressiveMode expressive;
    int               threads;
    int               eff_threads;
    bool              use_gpu;
};

static float whisper_measure_slice_u(const float *buf, size_t n, double gate_db, double gain) {
    if (!buf || n == 0) return 0.42f;
    float peak = 0.0f;
    float rms  = preview_compute_audio_stats(buf, n, &peak);
    double rms_db  = 20.0 * log10((double)rms  + 1e-6);
    double peak_db = 20.0 * log10((double)peak + 1e-6);
    /* Blend 60% RMS + 40% peak so explosive emphasis/yelling registers sharply. */
    double eff_db  = 0.60 * rms_db + 0.40 * (peak_db - 4.0);
    double span    = fmax(12.0, PREVIEW_YELL_CEILING_DB - gate_db);
    return (float)CLAMP(((eff_db - gate_db) / span) * gain, 0.0, 1.0);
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
        g_ptr_array_add(norms, preview_normalize_word_key(raw[i]));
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

static char *run_whisper_phrase(void *ctx_ptr, const float *pcm, size_t n) {
    VoxPreviewEngine *e = (VoxPreviewEngine *)ctx_ptr;
    size_t speech_ms = preview_count_speech_ms(pcm, n, e->base.min_rms);
    if (speech_ms < 200) return NULL;

    size_t sp0 = 0, sp1 = n;
    preview_find_speech_span(pcm, n, e->base.min_rms, &sp0, &sp1);
    const size_t lead_pad  = VOX_AUDIO_SAMPLE_RATE * 8 / 100;  /*  80 ms */
    const size_t trail_pad = VOX_AUDIO_SAMPLE_RATE * 12 / 100; /* 120 ms */
    size_t trim_start = (sp0 > lead_pad) ? (sp0 - lead_pad) : 0;
    size_t trim_end   = MIN(n, sp1 + trail_pad);
    if (trim_end <= trim_start + (VOX_AUDIO_SAMPLE_RATE / 5)) return NULL;

    const float *trimmed = pcm + trim_start;
    size_t       trim_n  = trim_end - trim_start;
    double       secs    = (double)trim_n / (double)VOX_AUDIO_SAMPLE_RATE;

    struct whisper_full_params wparams = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    wparams.n_threads        = e->eff_threads;
    wparams.audio_ctx        = 0;
    wparams.max_tokens       = CLAMP((int)(secs * 8.0) + 12, 16, 96);
    wparams.language         = (e->base.language && *e->base.language) ? e->base.language : "auto";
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

    struct whisper_context *ctx = vox_whisper_ctx_lock_and_get(e->model_path, e->use_gpu);
    if (!ctx) return NULL;

    int rc = whisper_full(ctx, wparams, trimmed, (int)trim_n);
    g_autoptr(GString) fresh = g_string_new(NULL);
    if (rc == 0) {
        int n_seg = whisper_full_n_segments(ctx);
        for (int i = 0; i < n_seg; i++) {
            if (whisper_full_get_segment_no_speech_prob(ctx, i) >= PREVIEW_NO_SPEECH_MAX) {
                continue;
            }
            g_autofree char *clean = preview_sanitize_text(whisper_full_get_segment_text(ctx, i));
            if (!clean) continue;
            if (fresh->len > 0) g_string_append_c(fresh, ' ');
            g_string_append(fresh, clean);
        }
    }
    vox_whisper_ctx_unlock();
    if (rc != 0 || fresh->len == 0) return NULL;

    g_autofree char *deduped = strip_repetition_loops(fresh->str);
    if (!deduped) return NULL;
    return vox_strip_whisper_hallucinations(deduped, speech_ms < 600);
}

static gpointer whisper_worker_thread(gpointer arg) {
    VoxPreviewEngine *e = (VoxPreviewEngine *)arg;
    struct whisper_context *warm = vox_whisper_ctx_lock_and_get(e->model_path, e->use_gpu);
    if (!warm) return NULL;
    vox_whisper_ctx_unlock();

    e->eff_threads = e->threads > 0 ? e->threads : CLAMP((int)g_get_num_processors() / 2, 2, 6);
    preview_run_worker_loop(
        &e->base,
        e,
        WHISPER_PHRASE_MIN_SAMPLES,
        WHISPER_PHRASE_MIN_DELTA,
        run_whisper_phrase,
        whisper_measure_slice_u
    );
    return NULL;
}

static VoxPreviewEngine *whispercpp_create(void) {
    VoxPreviewEngine *e = g_new0(VoxPreviewEngine, 1);
    preview_common_init(&e->base, WHISPER_PHRASE_MAX_SAMPLES);
    return e;
}

static void whispercpp_stop(VoxPreviewEngine *e) {
    if (!e) return;
    if (!atomic_exchange(&e->base.active, false)) return;
    preview_common_stop_audio_and_join(&e->base);
}

static void whispercpp_start_impl(
    VoxPreviewEngine *e,
    const VoxConfig  *cfg,
    const VoxPaths   *paths,
    bool              external_audio
) {
    if (!e || !cfg || !paths || !cfg->preview_enabled) return;
    if (!external_audio && g_strcmp0(vox_audio_backend()->name, "none") == 0) return;

    whispercpp_stop(e);

    g_autofree char *mpath = vox_whisper_resolve_model(cfg->preview_model);
    if (!mpath || !g_file_test(mpath, G_FILE_TEST_EXISTS)) return;

    g_free(e->model_path);
    e->model_path = g_steal_pointer(&mpath);
    preview_common_set_paths(&e->base, paths, cfg);

    fprintf(stderr, "rosie: live preview start (lang=%s, model=%s, shared_mic=%s)\n",
            e->base.language ? e->base.language : "auto",
            cfg->preview_model ? cfg->preview_model : "default",
            external_audio ? "yes" : "no");
    fflush(stderr);

    e->expressive       = cfg->preview_expressive;
    e->base.interval_ms = cfg->preview_interval_ms;
    e->threads          = cfg->preview_threads;
    e->use_gpu          = cfg->preview_use_gpu;
    e->base.gate_db     = cfg->audio_noise_gate_db;
    e->base.gain        = cfg->audio_gain;
    e->base.min_rms     = (float)pow(10.0, cfg->audio_noise_gate_db / 20.0);
    e->base.min_peak    = fmaxf(e->base.min_rms * 2.8f, 0.03f);

    preview_common_reset_pcm(&e->base);
    atomic_store(&e->base.active, true);
    if (!external_audio) {
        e->base.audio = vox_audio_backend()->start(preview_on_audio_samples, &e->base);
        if (!e->base.audio) {
            atomic_store(&e->base.active, false);
            return;
        }
    }

    e->base.worker = g_thread_new("rosie-preview", whisper_worker_thread, e);
}

static void whispercpp_start(VoxPreviewEngine *e, const VoxConfig *cfg, const VoxPaths *paths) {
    whispercpp_start_impl(e, cfg, paths, false);
}

static void whispercpp_start_external(VoxPreviewEngine *e, const VoxConfig *cfg, const VoxPaths *paths) {
    whispercpp_start_impl(e, cfg, paths, true);
}

static void whispercpp_feed_pcm(VoxPreviewEngine *e, const float *samples, size_t count) {
    if (!e || !samples || count == 0) return;
    preview_on_audio_samples(samples, count, &e->base);
}

static void whispercpp_destroy(VoxPreviewEngine *e) {
    if (!e) return;
    whispercpp_stop(e);
    g_free(e->model_path);
    preview_common_clear(&e->base);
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
    g_autofree char *mpath = vox_whisper_resolve_model(cfg->preview_model);
    if (!mpath || !g_file_test(mpath, G_FILE_TEST_EXISTS)) {
        snprintf(detail_out, detail_cap, "model '%s' not found (expected %s)",
                 cfg->preview_model ? cfg->preview_model : "small",
                 mpath ? mpath : "unset");
        return false;
    }

    const char *gpu_name = vox_whisper_gpu_device_name();
    if (cfg->preview_use_gpu && !gpu_name) {
        snprintf(detail_out, detail_cap,
                 "GPU backend missing (install ggml-vulkan on Arch/CachyOS, or set use_gpu=false with model=tiny)");
        return false;
    }

    snprintf(detail_out, detail_cap, "audio=%s | device=%s | model=%s | expressive=%s | interval=%dms",
             vox_audio_backend()->name,
             (cfg->preview_use_gpu && gpu_name) ? gpu_name : "CPU",
             cfg->preview_model,
             vox_expressive_name(cfg->preview_expressive),
             cfg->preview_interval_ms);
    return true;
}

static const VoxPreviewBackend kWhisperCppPreview = {
    .name           = "whispercpp",
    .create         = whispercpp_create,
    .start          = whispercpp_start,
    .start_external = whispercpp_start_external,
    .feed_pcm       = whispercpp_feed_pcm,
    .stop           = whispercpp_stop,
    .destroy        = whispercpp_destroy,
    .check_health   = whispercpp_check_health,
};

const VoxPreviewBackend *vox_preview_backend(void) {
    return &kWhisperCppPreview;
}
