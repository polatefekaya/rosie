/* Pure C17 Unified Dictation Pipeline Core implementation (ZERO GLib, ZERO GTK, ZERO Win32). */
#include "volly_pipeline.h"

#include "volly_audio_dsp.h"
#include "volly_base.h"
#include "volly_hallucination.h"
#include "volly_prompt.h"
#include "volly_voice_cmd.h"
#if defined(VOLLY_HAS_MTMD) || defined(VOLLY_HAS_LLAMA)
  #include "volly_gemma_ctx.h"
#endif

#include <math.h>
#include <stdlib.h>
#include <string.h>

void volly_pipeline_result_clear(VollyPipelineResult *res) {
    if (!res) return;
    free(res->final_text);
    free(res->paste_text);
    free(res->new_pause_buffer);
    memset(res, 0, sizeof(*res));
}

double volly_pipeline_measure_level(const float *pcm, size_t n, const VollyConfig *cfg) {
    if (!pcm || n == 0) return 0.0;
    double sum_sq = 0.0;
    float  peak   = 0.0f;
    for (size_t i = 0; i < n; i++) {
        float a = fabsf(pcm[i]);
        if (a > peak) peak = a;
        sum_sq += (double)pcm[i] * (double)pcm[i];
    }
    double gain   = (cfg && cfg->audio_gain > 0.1) ? cfg->audio_gain : 1.0;
    double gate   = cfg ? cfg->audio_noise_gate_db : -32.0;
    double ceil_d = cfg ? cfg->audio_ceiling_db : -8.0;
    double rms    = sqrt(sum_sq / (double)n);
    double rms_db = (rms  > 1e-6)  ? (20.0 * log10(rms  * gain)) : -90.0;
    double pk_db  = (peak > 1e-6f) ? (20.0 * log10((double)peak * gain)) : -90.0;
    double eff_db = rms_db * 0.55 + pk_db * 0.45;
    double span   = ceil_d - gate;
    if (span < 10.0) span = 10.0;
    double norm = VOLLY_CLAMP((eff_db - gate) / span, 0.0, 1.0);
    return pow(norm, 0.80);
}

bool volly_pipeline_has_speech(const float *pcm, size_t n, int sample_rate, const VollyConfig *cfg) {
    if (!pcm || sample_rate <= 0) return false;
    /* Require at least 120 ms of audio total */
    size_t min_total = (size_t)(sample_rate * 12 / 100);
    if (n < min_total) return false;

    double gain    = (cfg && cfg->audio_gain > 0.1) ? cfg->audio_gain : 1.0;
    double gate_db = cfg ? cfg->audio_noise_gate_db : -32.0;
    /* 25 ms frames so short trailing cues like "send it" (~200 ms) are NEVER dropped! */
    float  min_rms = (float)(pow(10.0, gate_db / 20.0) / gain) * 0.45f;
    float  min_pk  = min_rms * 2.2f;
    size_t frame   = (size_t)(sample_rate / 40); /* 25 ms */
    if (frame < 64) frame = 64;

    size_t active_frames = 0;
    for (size_t pos = 0; pos + frame <= n; pos += frame) {
        double sum_sq = 0.0;
        float  peak   = 0.0f;
        for (size_t i = 0; i < frame; i++) {
            float s = pcm[pos + i];
            float a = fabsf(s);
            if (a > peak) peak = a;
            sum_sq += (double)s * (double)s;
        }
        float rms = (float)sqrt(sum_sq / (double)frame);
        if (rms >= min_rms || peak >= min_pk) {
            active_frames++;
            if (active_frames >= 3) return true; /* >= 75 ms of speech energy */
        }
    }
    return false;
}

static bool text_looks_like_url(const char *s) {
    return s && (volly_str_starts_with(s, "http://") || volly_str_starts_with(s, "https://"));
}

void volly_pipeline_process_transcript(const VollyPipelineInput *in, VollyPipelineResult *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->action = VOLLY_PIPE_EMPTY;
    if (!in || !in->cfg) return;

    const VollyConfig *cfg     = in->cfg;
    const char        *profile = (in->app_profile && *in->app_profile) ? in->app_profile : "prose";

    /* 1. Multilingual silence-tail hallucination guard (Altyazı M.K., Bismillah, Thanks for watching, etc.) */
    char *raw = volly_strip_whisper_hallucinations(in->raw_transcript, false);

    /* 2. If paused via double-tap, stitch into pause buffer and return without pasting. */
    if (in->is_paused) {
        if (raw && *raw) {
            out->new_pause_buffer = (in->pause_buffer && *in->pause_buffer)
                ? volly_join_transcript_chunks(in->pause_buffer, raw)
                : volly_strdup(raw);
            out->action = VOLLY_PIPE_BUFFERED;
        }
        free(raw);
        return;
    }

    /* 3. Stitch any previously buffered pause segments with the fresh segment via smart seam joiner. */
    char *full_input = NULL;
    if (in->pause_buffer && *in->pause_buffer && raw && *raw) {
        full_input = volly_join_transcript_chunks(in->pause_buffer, raw);
    } else if (in->pause_buffer && *in->pause_buffer) {
        full_input = volly_strdup(in->pause_buffer);
    } else if (raw && *raw) {
        full_input = volly_strdup(raw);
    }
    free(raw);

    if (!full_input || !*full_input) {
        free(full_input);
        return;
    }

    bool submit_armed = in->submit_armed;
    bool is_edit      = (in->edit_selection && *in->edit_selection);

    /* 4. Pre-LLM opt-in Voice Commands (non-Edit mode only). */
    if (!is_edit && cfg->commands_enabled) {
        VollyVoiceCmdResult vcmd = volly_voice_cmd_match(cfg, full_input);
        if (vcmd.kind == VOLLY_VCMD_CANCEL) {
            volly_voice_cmd_clear(&vcmd);
            free(full_input);
            out->action = VOLLY_PIPE_CANCEL;
            return;
        }
        if (vcmd.kind == VOLLY_VCMD_LANG_TOGGLE ||
            vcmd.kind == VOLLY_VCMD_LANG_PRIMARY ||
            vcmd.kind == VOLLY_VCMD_LANG_SECONDARY) {
            const char *primary   = (cfg->primary_language   && *cfg->primary_language)   ? cfg->primary_language   : "en";
            const char *secondary = (cfg->secondary_language && *cfg->secondary_language) ? cfg->secondary_language : "tr";
            const char *cur       = (in->active_lang && *in->active_lang) ? in->active_lang : primary;
            const char *next      = primary;
            if (vcmd.kind == VOLLY_VCMD_LANG_SECONDARY) {
                next = secondary;
            } else if (vcmd.kind == VOLLY_VCMD_LANG_TOGGLE) {
                next = volly_str_ieq(cur, primary) ? secondary : primary;
            }
            volly_strlcpy(out->next_lang, next, sizeof(out->next_lang));
            out->action = VOLLY_PIPE_LANG_SWITCH;
            volly_voice_cmd_clear(&vcmd);
            free(full_input);
            return;
        }
        if (vcmd.kind == VOLLY_VCMD_SEND_ONLY) {
            volly_voice_cmd_clear(&vcmd);
            free(full_input);
            out->action      = VOLLY_PIPE_SEND_ONLY;
            out->auto_submit = true;
            return;
        }
        if (vcmd.kind == VOLLY_VCMD_SEND_TRAILING && vcmd.stripped_text) {
            free(full_input);
            full_input   = vcmd.stripped_text;
            vcmd.stripped_text = NULL;
            submit_armed = true;
        }
        volly_voice_cmd_clear(&vcmd);
    }

    /* 5. Voice Edit -> 0 ms Snippets -> 2-Pass Resident Gemma 4 Text Polish (Faithful / Polished). */
    char *stage_out  = NULL;
    bool  is_snippet = false;
    const char *hist_tag = profile;

    if (is_edit) {
        if (in->llm && in->llm->transform) {
            stage_out = in->llm->transform(
                cfg, in->edit_selection, full_input, profile, in->on_partial, in->userdata
            );
        }
        if (!stage_out || !*stage_out) {
            free(stage_out);
            stage_out = volly_strdup(in->edit_selection);
        }
        hist_tag = "edit";
    } else {
        const char *snippet = volly_config_match_snippet(cfg, full_input);
        if (snippet) {
            stage_out  = volly_strdup(snippet);
            hist_tag   = "snippet";
            is_snippet = true;
        } else {
            bool want_text_polish = !in->skip_llm_cleanup &&
                (cfg->cleanup_mode == VOLLY_CLEANUP_FAITHFUL || cfg->cleanup_mode == VOLLY_CLEANUP_POLISHED) &&
                in->llm && in->llm->cleanup;
            if (want_text_polish) {
                stage_out = in->llm->cleanup(cfg, full_input, profile, in->on_partial, in->userdata);
            }
            if (!stage_out || !*stage_out) {
                free(stage_out);
                stage_out = volly_strdup(full_input);
            }
        }
    }
    free(full_input);

    if (!stage_out || !*stage_out) {
        free(stage_out);
        if (submit_armed) {
            out->action      = VOLLY_PIPE_SEND_ONLY;
            out->auto_submit = true;
        }
        return;
    }

    /* 6. Post-LLM safety net: catch BOTH standalone AND trailing "send it" in case fillers/typos hid it pre-LLM! */
    if (!is_edit && !is_snippet && cfg->commands_enabled) {
        VollyVoiceCmdResult post_cmd = volly_voice_cmd_match(cfg, stage_out);
        if (post_cmd.kind == VOLLY_VCMD_SEND_ONLY) {
            volly_voice_cmd_clear(&post_cmd);
            free(stage_out);
            out->action      = VOLLY_PIPE_SEND_ONLY;
            out->auto_submit = true;
            return;
        }
        if (post_cmd.kind == VOLLY_VCMD_SEND_TRAILING && post_cmd.stripped_text) {
            free(stage_out);
            stage_out = post_cmd.stripped_text;
            post_cmd.stripped_text = NULL;
            submit_armed = true;
        }
        volly_voice_cmd_clear(&post_cmd);
    }

    /* 7. Deterministic 0 ms filler / stutter / crutch safety scrubber for Faithful & Polished. */
    char *final_text = NULL;
    if (!is_edit && !is_snippet &&
        (cfg->cleanup_mode == VOLLY_CLEANUP_FAITHFUL || cfg->cleanup_mode == VOLLY_CLEANUP_POLISHED)) {
        char *scrubbed = volly_llm_strip_fillers_ex(stage_out, cfg->cleanup_mode == VOLLY_CLEANUP_POLISHED);
        final_text = (scrubbed && *scrubbed) ? scrubbed : volly_strdup(stage_out);
        if (scrubbed && !*scrubbed) free(scrubbed);
    } else {
        final_text = volly_strdup(stage_out);
    }
    free(stage_out);

    if (!final_text || !*final_text) {
        free(final_text);
        if (submit_armed) {
            out->action      = VOLLY_PIPE_SEND_ONLY;
            out->auto_submit = true;
        }
        return;
    }

    /* 8. Smart trailing space for seamless back-to-back dictations ("Linux. This..."), skipped on
     *    submit/Enter, Voice Edit, snippets, and URLs! History always stores the clean trimmed text.
     */
    size_t flen = strlen(final_text);
    bool add_space = cfg->asr_trailing_space && !submit_armed && !is_edit && !is_snippet &&
                     !text_looks_like_url(final_text) &&
                     flen > 0 && final_text[flen - 1] != ' ' && final_text[flen - 1] != '\n';

    out->action      = VOLLY_PIPE_DELIVER;
    out->final_text  = final_text;
    out->paste_text  = add_space ? volly_asprintf("%s ", final_text) : volly_strdup(final_text);
    out->auto_submit = submit_armed;
    volly_strlcpy(out->history_tag, hist_tag, sizeof(out->history_tag));
}

char *volly_pipeline_transcribe_audio(
    const VollyConfig    *cfg,
    const float          *pcm_16k,
    size_t                n_samples,
    const char           *lang,
    const char           *app_profile,
    bool                  is_voice_edit,
    int                   max_tokens,
    const atomic_bool    *cancel,
    VollyPipelineStreamCb on_partial,
    void                 *userdata,
    double               *encode_ms_out,
    double               *total_ms_out
) {
    if (encode_ms_out) *encode_ms_out = 0.0;
    if (total_ms_out)  *total_ms_out  = 0.0;
#if !defined(VOLLY_HAS_MTMD)
    (void)cfg; (void)pcm_16k; (void)n_samples; (void)lang; (void)app_profile;
    (void)is_voice_edit; (void)max_tokens; (void)cancel; (void)on_partial; (void)userdata;
    return NULL;
#else
    if (!cfg || !pcm_16k || n_samples == 0) return NULL;
    if (cancel && atomic_load((atomic_bool *)cancel)) return NULL;
    if (!volly_pipeline_has_speech(pcm_16k, n_samples, 16000, cfg)) return NULL;

    VollyAudioDspOpts dopts = volly_audio_dsp_default_opts(cfg->audio_noise_gate_db);
    VollyAudioDspStats st = {0};
    size_t dsp_len = 0;
    float *dsp_pcm = volly_audio_dsp_process(pcm_16k, n_samples, 16000, &dopts, &dsp_len, &st);
    const float *use_pcm = (dsp_pcm && dsp_len > 0) ? dsp_pcm : pcm_16k;
    size_t       use_len = (dsp_pcm && dsp_len > 0) ? dsp_len : n_samples;

    char *sys = is_voice_edit
        ? volly_llm_build_audio_raw_prompt(cfg, lang)
        : volly_llm_build_audio_dictation_prompt(cfg, lang, app_profile ? app_profile : "prose");

    char *out = NULL;
    if (sys) {
        out = volly_gemma_generate_audio(
            cfg,
            sys,
            is_voice_edit ? "Transcribe the instruction." : "Transcribe and clean this dictation.",
            use_pcm,
            use_len,
            0.0f,
            max_tokens > 0 ? max_tokens : 512,
            cancel,
            false,
            on_partial,
            userdata,
            encode_ms_out,
            total_ms_out
        );
        free(sys);
    }
    free(dsp_pcm);
    return out;
#endif
}

#if defined(VOLLY_HAS_LLAMA) || defined(VOLLY_HAS_MTMD)
static char *gemma_llm_cleanup(
    const VollyConfig    *cfg,
    const char           *raw_text,
    const char           *app_profile,
    VollyPipelineStreamCb on_partial,
    void                 *userdata
) {
    if (!cfg || !raw_text || !*raw_text) return NULL;
    char *sys  = volly_llm_build_cleanup_prompt(cfg, app_profile);
    char *user = volly_asprintf("<transcript>\n%s\n</transcript>", raw_text);
    char *out  = NULL;
    if (sys && user) {
        out = volly_gemma_generate_text(cfg, sys, user, 0.0f, 512, on_partial, userdata);
    }
    free(sys);
    free(user);
    return out;
}

static char *gemma_llm_transform(
    const VollyConfig    *cfg,
    const char           *selection,
    const char           *instruction,
    const char           *app_profile,
    VollyPipelineStreamCb on_partial,
    void                 *userdata
) {
    if (!cfg || !selection || !*selection || !instruction || !*instruction) return NULL;
    char *sys  = volly_llm_build_edit_prompt(cfg, app_profile);
    char *user = volly_asprintf("Instruction: %s\n\nDraft text:\n%s", instruction, selection);
    char *out  = NULL;
    if (sys && user) {
        out = volly_gemma_generate_text(cfg, sys, user, 0.1f, 512, on_partial, userdata);
    }
    free(sys);
    free(user);
    return out;
}

static const VollyPipelineLlmOps kGemmaLlmOps = {
    .cleanup   = gemma_llm_cleanup,
    .transform = gemma_llm_transform,
};
#endif

const VollyPipelineLlmOps *volly_pipeline_gemma_llm_ops(void) {
#if defined(VOLLY_HAS_LLAMA) || defined(VOLLY_HAS_MTMD)
    return &kGemmaLlmOps;
#else
    return NULL;
#endif
}
