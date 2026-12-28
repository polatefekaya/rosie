/* Real-time live kinetic caption preview powered by shared Gemma 4 Audio (PREVIEW_BACKEND=gemma4).
 *
 * Shares the EXACT SAME resident Gemma 4 model + audio mmproj (`rosie_gemma_ctx`) as final ASR
 * and Voice Edit — ZERO Whisper dependency, ZERO extra VRAM!
 */
#include "preview.h"

#include "core/rosie_gemma_ctx.h"
#include "core/rosie_prompt.h"
#include "hallucination.h"
#include "preview_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GEMMA_PHRASE_MAX_SAMPLES (VOX_AUDIO_SAMPLE_RATE * 6)
#define GEMMA_PHRASE_MIN_SAMPLES (VOX_AUDIO_SAMPLE_RATE * 50 / 100)
#define GEMMA_PHRASE_MIN_DELTA   (VOX_AUDIO_SAMPLE_RATE * 35 / 100)

struct VoxPreviewEngine {
    PreviewCommon base;
    VoxConfig     cfg_copy;
};

static float gemma4_measure_slice_u(const float *pcm, size_t n, double gate_db, double gain) {
    if (!pcm || n == 0) return 0.35f;
    float peak = 0.0f;
    float rms  = preview_compute_audio_stats(pcm, n, &peak);
    double rms_db  = (rms > 1e-6f)  ? (20.0 * log10((double)rms  * gain)) : -90.0;
    double peak_db = (peak > 1e-6f) ? (20.0 * log10((double)peak * gain)) : -90.0;
    double eff_db  = rms_db * 0.45 + peak_db * 0.55;
    double span    = fmax(12.0, PREVIEW_YELL_CEILING_DB - gate_db);
    double lin     = (eff_db - gate_db) / span;
    if (lin < 0.0) lin = 0.0;
    if (lin > 1.0) lin = 1.0;
    return (float)pow(lin, 0.78);
}

static char *run_gemma_preview_phrase(void *ctx, const float *pcm, size_t n) {
    VoxPreviewEngine *e = (VoxPreviewEngine *)ctx;
    size_t speech_ms = preview_count_speech_ms(pcm, n, e->base.min_rms);
    if (speech_ms < 200) return NULL;

    size_t sp0 = 0, sp1 = n;
    preview_find_speech_span(pcm, n, e->base.min_rms, &sp0, &sp1);
    const size_t lead_pad  = VOX_AUDIO_SAMPLE_RATE * 10 / 100; /* 100 ms */
    const size_t trail_pad = VOX_AUDIO_SAMPLE_RATE * 14 / 100; /* 140 ms */
    size_t trim_start = (sp0 > lead_pad) ? (sp0 - lead_pad) : 0;
    size_t trim_end   = MIN(n, sp1 + trail_pad);
    if (trim_end <= trim_start + (VOX_AUDIO_SAMPLE_RATE / 5)) return NULL;

    const float *trimmed = pcm + trim_start;
    size_t       trim_n  = trim_end - trim_start;
    double       secs    = (double)trim_n / (double)VOX_AUDIO_SAMPLE_RATE;
    int          max_tok = CLAMP((int)(secs * 8.0) + 12, 16, 72);

    char *sys_prompt = rosie_llm_build_audio_preview_prompt(&e->cfg_copy, e->base.language);
    if (!sys_prompt) return NULL;

    atomic_bool cancel_flag = !atomic_load(&e->base.active);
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

    g_autofree char *clean = preview_sanitize_text(raw);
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

static gpointer gemma4_worker_thread(gpointer arg) {
    VoxPreviewEngine *e = (VoxPreviewEngine *)arg;
    if (!rosie_gemma_preload(&e->cfg_copy, true)) return NULL;
    preview_run_worker_loop(
        &e->base,
        e,
        GEMMA_PHRASE_MIN_SAMPLES,
        GEMMA_PHRASE_MIN_DELTA,
        run_gemma_preview_phrase,
        gemma4_measure_slice_u
    );
    return NULL;
}

static VoxPreviewEngine *gemma4_preview_create(void) {
    VoxPreviewEngine *e = g_new0(VoxPreviewEngine, 1);
    preview_common_init(&e->base, GEMMA_PHRASE_MAX_SAMPLES);
    return e;
}

static void gemma4_preview_stop(VoxPreviewEngine *e) {
    if (!e) return;
    if (!atomic_exchange(&e->base.active, false)) return;

    /* Preempt any in-flight Gemma 4 preview decode on the very next token (~6 ms!). */
    rosie_gemma_set_preempt_preview(true);
    preview_common_stop_audio_and_join(&e->base);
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

    preview_common_set_paths(&e->base, paths, cfg);
    e->base.interval_ms = CLAMP(cfg->preview_interval_ms, 250, 3000);
    e->base.gate_db     = CLAMP(cfg->audio_noise_gate_db, -70.0, -10.0);
    e->base.gain        = CLAMP(cfg->audio_gain, 0.2, 4.0);
    e->base.min_rms     = (float)pow(10.0, e->base.gate_db / 20.0);
    e->base.min_peak    = e->base.min_rms * 2.2f;

    preview_common_reset_pcm(&e->base);
    rosie_gemma_set_preempt_preview(false);
    atomic_store(&e->base.active, true);

    if (!external_audio) {
        e->base.audio = vox_audio_backend()->start(preview_on_audio_samples, &e->base);
        if (!e->base.audio) {
            atomic_store(&e->base.active, false);
            return;
        }
    }

    e->base.worker = g_thread_new("rosie-gemma-prev", gemma4_worker_thread, e);
}

static void gemma4_preview_start(VoxPreviewEngine *e, const VoxConfig *cfg, const VoxPaths *paths) {
    gemma4_preview_start_impl(e, cfg, paths, false);
}

static void gemma4_preview_start_external(VoxPreviewEngine *e, const VoxConfig *cfg, const VoxPaths *paths) {
    gemma4_preview_start_impl(e, cfg, paths, true);
}

static void gemma4_preview_feed_pcm(VoxPreviewEngine *e, const float *samples, size_t count) {
    if (!e) return;
    preview_on_audio_samples(samples, count, &e->base);
}

static void gemma4_preview_destroy(VoxPreviewEngine *e) {
    if (!e) return;
    gemma4_preview_stop(e);
    vox_config_clear(&e->cfg_copy);
    preview_common_clear(&e->base);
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
