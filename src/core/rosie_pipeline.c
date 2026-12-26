/* Pure C17 Unified Dictation Pipeline Core implementation (ZERO GLib, ZERO GTK, ZERO Win32). */
#include "rosie_pipeline.h"

#include "rosie_audio_dsp.h"
#include "rosie_base.h"
#include "rosie_hallucination.h"
#include "rosie_prompt.h"
#include "rosie_voice_cmd.h"
#if defined(ROSIE_HAS_MTMD) || defined(ROSIE_HAS_LLAMA)
  #include "rosie_gemma_ctx.h"
#endif

#include <math.h>
#include <stdlib.h>
#include <string.h>

void rosie_pipeline_result_clear(RosiePipelineResult *res) {
    if (!res) return;
    free(res->final_text);
    free(res->paste_text);
    free(res->new_pause_buffer);
    memset(res, 0, sizeof(*res));
}

double rosie_pipeline_measure_level(const float *pcm, size_t n, const RosieConfig *cfg) {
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
    double norm = ROSIE_CLAMP((eff_db - gate) / span, 0.0, 1.0);
    return pow(norm, 0.80);
}

bool rosie_pipeline_has_speech(const float *pcm, size_t n, int sample_rate, const RosieConfig *cfg) {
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
    return s && (rosie_str_starts_with(s, "http://") || rosie_str_starts_with(s, "https://"));
}

/* Strip a single trailing '.' (preserving ellipsis '...', '?', '!') for casual [apps.<class>] rules. */
static void strip_single_end_period(char *s) {
    if (!s) return;
    size_t n = strlen(s);
    while (n > 0 && s[n - 1] == ' ') n--;
    if (n >= 2 && s[n - 1] == '.' && s[n - 2] != '.') {
        s[n - 1] = '\0';
    }
}

void rosie_pipeline_process_transcript(const RosiePipelineInput *in, RosiePipelineResult *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->action = ROSIE_PIPE_EMPTY;
    if (!in || !in->cfg) return;

    const RosieConfig  *cfg     = in->cfg;
    const char         *profile = (in->app_profile && *in->app_profile) ? in->app_profile : "prose";
    const RosieAppRule *rule    = rosie_config_match_app_rule(cfg, in->app_id, in->window_title);
    RosieCleanupMode eff_cleanup = (rule && rule->cleanup_mode >= 0)
        ? (RosieCleanupMode)rule->cleanup_mode : cfg->cleanup_mode;
    bool eff_trailing_space = (rule && rule->trailing_space >= 0)
        ? (rule->trailing_space != 0) : cfg->asr_trailing_space;
    bool eff_drop_period = (rule && rule->drop_end_period == 1);

    /* 1. Multilingual silence-tail hallucination guard (Altyazı M.K., Bismillah, Thanks for watching, etc.) */
    char *raw = rosie_strip_whisper_hallucinations(in->raw_transcript, false);

    /* 2. If paused via double-tap, stitch into pause buffer and return without pasting. */
    if (in->is_paused) {
        if (raw && *raw) {
            out->new_pause_buffer = (in->pause_buffer && *in->pause_buffer)
                ? rosie_join_transcript_chunks(in->pause_buffer, raw)
                : rosie_strdup(raw);
            out->action = ROSIE_PIPE_BUFFERED;
        }
        free(raw);
        return;
    }

    /* 3. Stitch any previously buffered pause segments with the fresh segment via smart seam joiner. */
    char *full_input = NULL;
    if (in->pause_buffer && *in->pause_buffer && raw && *raw) {
        full_input = rosie_join_transcript_chunks(in->pause_buffer, raw);
    } else if (in->pause_buffer && *in->pause_buffer) {
        full_input = rosie_strdup(in->pause_buffer);
    } else if (raw && *raw) {
        full_input = rosie_strdup(raw);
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
        RosieVoiceCmdResult vcmd = rosie_voice_cmd_match(cfg, full_input);
        if (vcmd.kind == ROSIE_VCMD_CANCEL) {
            rosie_voice_cmd_clear(&vcmd);
            free(full_input);
            out->action = ROSIE_PIPE_CANCEL;
            return;
        }
        if (vcmd.kind == ROSIE_VCMD_LANG_TOGGLE ||
            vcmd.kind == ROSIE_VCMD_LANG_PRIMARY ||
            vcmd.kind == ROSIE_VCMD_LANG_SECONDARY) {
            const char *primary   = (cfg->primary_language   && *cfg->primary_language)   ? cfg->primary_language   : "en";
            const char *secondary = (cfg->secondary_language && *cfg->secondary_language) ? cfg->secondary_language : "tr";
            const char *cur       = (in->active_lang && *in->active_lang) ? in->active_lang : primary;
            const char *next      = primary;
            if (vcmd.kind == ROSIE_VCMD_LANG_SECONDARY) {
                next = secondary;
            } else if (vcmd.kind == ROSIE_VCMD_LANG_TOGGLE) {
                next = rosie_str_ieq(cur, primary) ? secondary : primary;
            }
            rosie_strlcpy(out->next_lang, next, sizeof(out->next_lang));
            out->action = ROSIE_PIPE_LANG_SWITCH;
            rosie_voice_cmd_clear(&vcmd);
            free(full_input);
            return;
        }
        if (vcmd.kind == ROSIE_VCMD_REMEMBER_WORD && vcmd.stripped_text) {
            out->action     = ROSIE_PIPE_REMEMBER_WORD;
            out->final_text = vcmd.stripped_text;
            vcmd.stripped_text = NULL;
            rosie_voice_cmd_clear(&vcmd);
            free(full_input);
            return;
        }
        if (vcmd.kind == ROSIE_VCMD_SEND_ONLY) {
            rosie_voice_cmd_clear(&vcmd);
            free(full_input);
            out->action      = ROSIE_PIPE_SEND_ONLY;
            out->auto_submit = true;
            return;
        }
        if (vcmd.kind == ROSIE_VCMD_SEND_TRAILING && vcmd.stripped_text) {
            free(full_input);
            full_input   = vcmd.stripped_text;
            vcmd.stripped_text = NULL;
            submit_armed = true;
        }
        rosie_voice_cmd_clear(&vcmd);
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
            stage_out = rosie_strdup(in->edit_selection);
        }
        hist_tag = "edit";
    } else {
        const char *snippet = rosie_config_match_snippet(cfg, full_input);
        if (snippet) {
            stage_out  = rosie_strdup(snippet);
            hist_tag   = "snippet";
            is_snippet = true;
        } else {
            bool want_text_polish = !in->skip_llm_cleanup && !in->is_translate &&
                (eff_cleanup == ROSIE_CLEANUP_FAITHFUL || eff_cleanup == ROSIE_CLEANUP_POLISHED) &&
                in->llm && in->llm->cleanup;
            if (want_text_polish) {
                RosieConfig tmp_cfg = *cfg;
                tmp_cfg.cleanup_mode = eff_cleanup;
                stage_out = in->llm->cleanup(&tmp_cfg, full_input, profile, in->on_partial, in->userdata);
            }
            if (!stage_out || !*stage_out) {
                free(stage_out);
                stage_out = rosie_strdup(full_input);
            }
            if (in->is_translate) hist_tag = "translate";
        }
    }
    free(full_input);

    if (!stage_out || !*stage_out) {
        free(stage_out);
        if (submit_armed) {
            out->action      = ROSIE_PIPE_SEND_ONLY;
            out->auto_submit = true;
        }
        return;
    }

    /* 6. Post-LLM safety net: catch BOTH standalone AND trailing "send it" in case fillers/typos hid it pre-LLM! */
    if (!is_edit && !is_snippet && cfg->commands_enabled) {
        RosieVoiceCmdResult post_cmd = rosie_voice_cmd_match(cfg, stage_out);
        if (post_cmd.kind == ROSIE_VCMD_SEND_ONLY) {
            rosie_voice_cmd_clear(&post_cmd);
            free(stage_out);
            out->action      = ROSIE_PIPE_SEND_ONLY;
            out->auto_submit = true;
            return;
        }
        if (post_cmd.kind == ROSIE_VCMD_SEND_TRAILING && post_cmd.stripped_text) {
            free(stage_out);
            stage_out = post_cmd.stripped_text;
            post_cmd.stripped_text = NULL;
            submit_armed = true;
        }
        rosie_voice_cmd_clear(&post_cmd);
    }

    /* 7. Deterministic 0 ms filler / stutter / crutch safety scrubber + per-app drop_end_period. */
    char *final_text = NULL;
    if (!is_edit && !is_snippet && !in->is_translate &&
        (eff_cleanup == ROSIE_CLEANUP_FAITHFUL || eff_cleanup == ROSIE_CLEANUP_POLISHED)) {
        char *scrubbed = rosie_llm_strip_fillers_ex(stage_out, eff_cleanup == ROSIE_CLEANUP_POLISHED);
        final_text = (scrubbed && *scrubbed) ? scrubbed : rosie_strdup(stage_out);
        if (scrubbed && !*scrubbed) free(scrubbed);
    } else {
        final_text = rosie_strdup(stage_out);
    }
    free(stage_out);

    if (final_text && eff_drop_period && !is_edit && !is_snippet && !text_looks_like_url(final_text)) {
        strip_single_end_period(final_text);
    }

    if (!final_text || !*final_text) {
        free(final_text);
        if (submit_armed) {
            out->action      = ROSIE_PIPE_SEND_ONLY;
            out->auto_submit = true;
        }
        return;
    }

    /* 8. Smart trailing space for seamless back-to-back dictations ("Linux. This..."), skipped on
     *    submit/Enter, Voice Edit, snippets, and URLs! History always stores the clean trimmed text.
     */
    size_t flen = strlen(final_text);
    bool add_space = eff_trailing_space && !submit_armed && !is_edit && !is_snippet &&
                     !text_looks_like_url(final_text) &&
                     flen > 0 && final_text[flen - 1] != ' ' && final_text[flen - 1] != '\n';

    out->action      = ROSIE_PIPE_DELIVER;
    out->final_text  = final_text;
    out->paste_text  = add_space ? rosie_asprintf("%s ", final_text) : rosie_strdup(final_text);
    out->auto_submit = submit_armed;
    rosie_strlcpy(out->history_tag, hist_tag, sizeof(out->history_tag));
}

char *rosie_pipeline_polish_chunk(
    const RosieConfig         *cfg,
    const char                *raw_chunk,
    const char                *app_profile,
    const RosiePipelineLlmOps *llm,
    RosiePipelineStreamCb      on_partial,
    void                      *userdata,
    bool                      *send_triggered_out
) {
    if (send_triggered_out) *send_triggered_out = false;
    if (!cfg || !raw_chunk || !*raw_chunk) return NULL;
    char *clean = rosie_strip_whisper_hallucinations(raw_chunk, false);
    if (!clean || !*clean) {
        free(clean);
        return NULL;
    }

    /* Detect & strip voice commands BEFORE LLM cleanup so Polished mode can NEVER delete "send it"! */
    bool had_trailing_send = false;
    if (cfg->commands_enabled) {
        RosieVoiceCmdResult vcmd = rosie_voice_cmd_match(cfg, clean);
        if (vcmd.kind == ROSIE_VCMD_SEND_ONLY) {
            rosie_voice_cmd_clear(&vcmd);
            if (send_triggered_out) {
                *send_triggered_out = true;
                free(clean);
                return NULL;
            }
            return clean;
        }
        if (vcmd.kind == ROSIE_VCMD_SEND_TRAILING && vcmd.stripped_text) {
            free(clean);
            clean = vcmd.stripped_text;
            vcmd.stripped_text = NULL;
            had_trailing_send = true;
            if (send_triggered_out) *send_triggered_out = true;
            rosie_voice_cmd_clear(&vcmd);
        } else {
            bool is_other_cmd = (vcmd.kind != ROSIE_VCMD_NONE);
            rosie_voice_cmd_clear(&vcmd);
            if (is_other_cmd) return clean;
        }
    }

    const char *profile = (app_profile && *app_profile) ? app_profile : "prose";
    bool want_polish =
        (cfg->cleanup_mode == ROSIE_CLEANUP_FAITHFUL || cfg->cleanup_mode == ROSIE_CLEANUP_POLISHED) &&
        llm && llm->cleanup;

    char *polished = NULL;
    if (want_polish) {
        polished = llm->cleanup(cfg, clean, profile, on_partial, userdata);
    }
    if (!polished || !*polished) {
        free(polished);
        polished = clean;
        clean = NULL;
    } else {
        free(clean);
    }

    /* Post-polish safety net: catch trailing/standalone "send it" even if fillers hid it pre-LLM! */
    if (!had_trailing_send && cfg->commands_enabled && polished && *polished) {
        RosieVoiceCmdResult post = rosie_voice_cmd_match(cfg, polished);
        if (post.kind == ROSIE_VCMD_SEND_ONLY) {
            rosie_voice_cmd_clear(&post);
            if (send_triggered_out) {
                *send_triggered_out = true;
                free(polished);
                return NULL;
            }
            return polished;
        }
        if (post.kind == ROSIE_VCMD_SEND_TRAILING && post.stripped_text) {
            free(polished);
            polished = post.stripped_text;
            post.stripped_text = NULL;
            had_trailing_send = true;
            if (send_triggered_out) *send_triggered_out = true;
        }
        rosie_voice_cmd_clear(&post);
    }

    if (cfg->cleanup_mode == ROSIE_CLEANUP_FAITHFUL || cfg->cleanup_mode == ROSIE_CLEANUP_POLISHED) {
        char *scrubbed = rosie_llm_strip_fillers_ex(polished, cfg->cleanup_mode == ROSIE_CLEANUP_POLISHED);
        if (scrubbed && *scrubbed) {
            free(polished);
            polished = scrubbed;
        } else {
            free(scrubbed);
        }
    }

    if (had_trailing_send && !send_triggered_out && polished && *polished) {
        char *reattached = rosie_asprintf("%s send it", polished);
        if (reattached) {
            free(polished);
            polished = reattached;
        }
    }
    return polished;
}

char *rosie_pipeline_transcribe_audio_opts(
    const RosieConfig              *cfg,
    const float                    *pcm_16k,
    size_t                          n_samples,
    const RosieAudioTranscribeOpts *opts,
    const atomic_bool              *cancel,
    RosiePipelineStreamCb           on_partial,
    void                           *userdata,
    double                         *encode_ms_out,
    double                         *total_ms_out
) {
    if (encode_ms_out) *encode_ms_out = 0.0;
    if (total_ms_out)  *total_ms_out  = 0.0;
#if !defined(ROSIE_HAS_MTMD)
    (void)cfg; (void)pcm_16k; (void)n_samples; (void)opts; (void)cancel;
    (void)on_partial; (void)userdata;
    return NULL;
#else
    if (!cfg || !pcm_16k || n_samples == 0) return NULL;
    if (cancel && atomic_load((atomic_bool *)cancel)) return NULL;
    if (!rosie_pipeline_has_speech(pcm_16k, n_samples, 16000, cfg)) return NULL;

    RosieAudioTranscribeOpts def = {0};
    const RosieAudioTranscribeOpts *o = opts ? opts : &def;

    RosieAudioDspOpts dopts = rosie_audio_dsp_default_opts(cfg->audio_noise_gate_db);
    RosieAudioDspStats st = {0};
    size_t dsp_len = 0;
    float *dsp_pcm = rosie_audio_dsp_process(pcm_16k, n_samples, 16000, &dopts, &dsp_len, &st);
    const float *use_pcm = (dsp_pcm && dsp_len > 0) ? dsp_pcm : pcm_16k;
    size_t       use_len = (dsp_pcm && dsp_len > 0) ? dsp_len : n_samples;

    bool has_img = (o->screen_img && o->screen_img->rgb && o->screen_img->width > 0 && o->screen_img->height > 0);
    const char *profile = (o->app_profile && *o->app_profile) ? o->app_profile : "prose";
    char *sys = NULL;
    const char *hint = "Transcribe and clean this dictation.";

    if (o->is_voice_edit) {
        sys  = rosie_llm_build_audio_raw_prompt(cfg, o->lang);
        hint = "Transcribe the instruction.";
    } else if (o->translate_target && *o->translate_target) {
        sys  = rosie_llm_build_audio_translate_prompt(cfg, o->translate_target, profile, o->tone_hint, o->prev_context);
        hint = "Translate the spoken audio directly into the target language.";
    } else {
        sys = rosie_llm_build_audio_dictation_prompt_styled(
            cfg, o->lang, profile, o->window_title, o->prev_context, o->tone_hint, has_img
        );
    }

    char *out = NULL;
    if (sys) {
        out = rosie_gemma_generate_audio_vision(
            cfg,
            sys,
            hint,
            use_pcm,
            use_len,
            has_img ? o->screen_img : NULL,
            0.0f,
            o->max_tokens > 0 ? o->max_tokens : 512,
            cancel,
            false,
            on_partial,
            userdata,
            encode_ms_out,
            total_ms_out
        );
        free(sys);
    }
    /* Defense-in-depth: if multimodal ASR still echoed the active window title verbatim on a
     * short/quiet clip, discard the echo and retry cleanly with a zero-context raw audio prompt! */
    if (out && *out && o->window_title && *o->window_title &&
        rosie_is_window_title_echo(out, o->window_title)) {
        free(out);
        out = NULL;
        char *raw_sys = rosie_llm_build_audio_raw_prompt(cfg, o->lang);
        if (raw_sys) {
            out = rosie_gemma_generate_audio_vision(
                cfg,
                raw_sys,
                "Transcribe only what the speaker said.",
                use_pcm,
                use_len,
                NULL,
                0.0f,
                o->max_tokens > 0 ? o->max_tokens : 256,
                cancel,
                false,
                on_partial,
                userdata,
                encode_ms_out,
                total_ms_out
            );
            free(raw_sys);
            if (out && rosie_is_window_title_echo(out, o->window_title)) {
                free(out);
                out = NULL;
            }
        }
    }
    free(dsp_pcm);
    return out;
#endif
}

char *rosie_pipeline_transcribe_audio_ex(
    const RosieConfig    *cfg,
    const float          *pcm_16k,
    size_t                n_samples,
    const char           *lang,
    const char           *app_profile,
    const char           *prev_context,
    bool                  is_voice_edit,
    int                   max_tokens,
    const atomic_bool    *cancel,
    RosiePipelineStreamCb on_partial,
    void                 *userdata,
    double               *encode_ms_out,
    double               *total_ms_out
) {
    RosieAudioTranscribeOpts opts = {
        .lang          = lang,
        .app_profile   = app_profile,
        .prev_context  = prev_context,
        .is_voice_edit = is_voice_edit,
        .max_tokens    = max_tokens,
    };
    return rosie_pipeline_transcribe_audio_opts(
        cfg, pcm_16k, n_samples, &opts, cancel, on_partial, userdata, encode_ms_out, total_ms_out
    );
}

char *rosie_pipeline_transcribe_audio(
    const RosieConfig    *cfg,
    const float          *pcm_16k,
    size_t                n_samples,
    const char           *lang,
    const char           *app_profile,
    bool                  is_voice_edit,
    int                   max_tokens,
    const atomic_bool    *cancel,
    RosiePipelineStreamCb on_partial,
    void                 *userdata,
    double               *encode_ms_out,
    double               *total_ms_out
) {
    return rosie_pipeline_transcribe_audio_ex(
        cfg, pcm_16k, n_samples, lang, app_profile, NULL,
        is_voice_edit, max_tokens, cancel, on_partial, userdata,
        encode_ms_out, total_ms_out
    );
}

#if defined(ROSIE_HAS_MTMD)
static void preview_pcm_stats(const float *pcm, size_t n, float *rms_out, float *peak_out) {
    double sum_sq = 0.0;
    float  peak   = 0.0f;
    for (size_t i = 0; i < n; i++) {
        float a = fabsf(pcm[i]);
        if (a > peak) peak = a;
        sum_sq += (double)pcm[i] * (double)pcm[i];
    }
    if (peak_out) *peak_out = peak;
    if (rms_out)  *rms_out  = (n > 0) ? (float)sqrt(sum_sq / (double)n) : 0.0f;
}

static char *sanitize_preview_ascii_utf8(const char *raw) {
    if (!raw || !*raw) return NULL;
    size_t len = strlen(raw);
    char *buf = (char *)malloc(len + 1);
    if (!buf) return NULL;
    size_t out = 0;
    bool has_alnum = false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c < 0x20u && c != ' ') continue;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') || c >= 0x80u) {
            has_alnum = true;
        }
        buf[out++] = (char)c;
    }
    buf[out] = '\0';

    /* Trim leading/trailing spaces in-place */
    size_t lead = 0;
    while (buf[lead] == ' ') lead++;
    size_t tlen = out - lead;
    while (tlen > 0 && buf[lead + tlen - 1] == ' ') tlen--;
    if (lead > 0 && tlen > 0) memmove(buf, buf + lead, tlen);
    buf[tlen] = '\0';

    if (!has_alnum || tlen == 0 ||
        (buf[0] == '[' && buf[tlen - 1] == ']') ||
        (buf[0] == '(' && buf[tlen - 1] == ')') ||
        (buf[0] == '*' && buf[tlen - 1] == '*')) {
        free(buf);
        return NULL;
    }
    char *low = rosie_utf8_tolower(buf);
    bool reject = low && (
        strstr(low, "no speech") || strstr(low, "cannot transcribe") ||
        strstr(low, "didn't hear") || strstr(low, "audio is silent") ||
        strstr(low, "nothing to transcribe") || strstr(low, "short audio clip") ||
        strstr(low, "domain spelling") || strstr(low, "active window") ||
        strstr(low, "prior sentence") || strstr(low, "output nothing")
    );
    free(low);
    if (reject) {
        free(buf);
        return NULL;
    }
    return buf;
}
#endif

char *rosie_pipeline_transcribe_preview(
    const RosieConfig *cfg,
    const float       *pcm_16k,
    size_t             n_samples,
    const char        *lang,
    const atomic_bool *cancel,
    double            *total_ms_out
) {
    if (total_ms_out) *total_ms_out = 0.0;
#if !defined(ROSIE_HAS_MTMD)
    (void)cfg; (void)pcm_16k; (void)n_samples; (void)lang; (void)cancel;
    return NULL;
#else
    if (!cfg || !pcm_16k || n_samples < 3200u) return NULL; /* >= 200 ms */
    if (cancel && atomic_load((atomic_bool *)cancel)) return NULL;

    /* Adaptive speech-span detector: works identically for desktop mics AND quieter phone mics! */
    float global_rms = 0.0f, global_pk = 0.0f;
    preview_pcm_stats(pcm_16k, n_samples, &global_rms, &global_pk);
    if (global_pk < 0.004f || global_rms < 0.0012f) return NULL;

    double gain    = (cfg->audio_gain > 0.1) ? cfg->audio_gain : 1.0;
    double gate_db = cfg->audio_noise_gate_db;
    float  cfg_rms = (float)(pow(10.0, gate_db / 20.0) / gain) * 0.45f;
    float  dyn_rms = global_rms * 0.35f;
    float  min_rms = (dyn_rms < cfg_rms) ? dyn_rms : cfg_rms;
    if (min_rms < 0.0015f) min_rms = 0.0015f;

    const size_t frame = 800u; /* 50 ms @ 16 kHz */
    size_t sp0 = n_samples, sp1 = 0, active_frames = 0;
    for (size_t pos = 0; pos + frame <= n_samples; pos += frame) {
        float r = 0.0f, pk = 0.0f;
        preview_pcm_stats(pcm_16k + pos, frame, &r, &pk);
        if (r >= min_rms || pk >= min_rms * 2.5f) {
            if (sp0 == n_samples) sp0 = pos;
            sp1 = pos + frame;
            active_frames++;
        }
    }
    size_t speech_ms = active_frames * 50u;
    if (speech_ms < 180u || sp0 >= sp1) return NULL;

    const size_t lead_pad  = 1600u; /* 100 ms */
    const size_t trail_pad = 2240u; /* 140 ms */
    size_t t0 = (sp0 > lead_pad) ? (sp0 - lead_pad) : 0;
    size_t t1 = (sp1 + trail_pad < n_samples) ? (sp1 + trail_pad) : n_samples;
    if (t1 <= t0 + 3200u) return NULL;

    const float *trimmed = pcm_16k + t0;
    size_t       trim_n  = t1 - t0;

    /* Mild auto-gain normalization for quiet phone mics so Gemma 4 hears crisp consonants */
    float *norm_buf = NULL;
    if (global_pk > 0.004f && global_pk < 0.18f) {
        float boost = 0.32f / global_pk;
        if (boost > 6.0f) boost = 6.0f;
        norm_buf = (float *)malloc(trim_n * sizeof(float));
        if (norm_buf) {
            for (size_t i = 0; i < trim_n; i++) {
                float v = trimmed[i] * boost;
                if (v > 0.98f) v = 0.98f;
                else if (v < -0.98f) v = -0.98f;
                norm_buf[i] = v;
            }
            trimmed = norm_buf;
        }
    }

    double secs    = (double)trim_n / 16000.0;
    int    max_tok = (int)(secs * 8.0) + 14;
    if (max_tok < 18) max_tok = 18;
    if (max_tok > 72) max_tok = 72;

    char *sys_prompt = rosie_llm_build_audio_preview_prompt(cfg, lang);
    if (!sys_prompt) {
        free(norm_buf);
        return NULL;
    }

    char *raw = rosie_gemma_generate_audio(
        cfg,
        sys_prompt,
        NULL,
        trimmed,
        trim_n,
        0.0f,
        max_tok,
        cancel,
        true, /* is_preview = true -> < 8 ms preemption on STOP! */
        NULL,
        NULL,
        NULL,
        total_ms_out
    );
    free(sys_prompt);
    free(norm_buf);
    if (!raw) return NULL;

    char *clean = sanitize_preview_ascii_utf8(raw);
    free(raw);
    if (!clean) return NULL;

    char *filtered = rosie_strip_whisper_hallucinations(clean, speech_ms < 600u);
    free(clean);
    return filtered;
#endif
}

#if defined(ROSIE_HAS_LLAMA) || defined(ROSIE_HAS_MTMD)
static char *gemma_llm_cleanup(
    const RosieConfig    *cfg,
    const char           *raw_text,
    const char           *app_profile,
    RosiePipelineStreamCb on_partial,
    void                 *userdata
) {
    if (!cfg || !raw_text || !*raw_text) return NULL;
    char *sys  = rosie_llm_build_cleanup_prompt(cfg, app_profile);
    char *user = rosie_asprintf("<transcript>\n%s\n</transcript>", raw_text);
    char *out  = NULL;
    if (sys && user) {
        out = rosie_gemma_generate_text(cfg, sys, user, 0.0f, 512, on_partial, userdata);
    }
    free(sys);
    free(user);
    return out;
}

static char *gemma_llm_transform(
    const RosieConfig    *cfg,
    const char           *selection,
    const char           *instruction,
    const char           *app_profile,
    RosiePipelineStreamCb on_partial,
    void                 *userdata
) {
    if (!cfg || !selection || !*selection || !instruction || !*instruction) return NULL;
    char *sys  = rosie_llm_build_edit_prompt(cfg, app_profile);
    char *user = rosie_asprintf("Instruction: %s\n\nDraft text:\n%s", instruction, selection);
    char *out  = NULL;
    if (sys && user) {
        out = rosie_gemma_generate_text(cfg, sys, user, 0.1f, 512, on_partial, userdata);
    }
    free(sys);
    free(user);
    return out;
}

static const RosiePipelineLlmOps kGemmaLlmOps = {
    .cleanup   = gemma_llm_cleanup,
    .transform = gemma_llm_transform,
};
#endif

const RosiePipelineLlmOps *rosie_pipeline_gemma_llm_ops(void) {
#if defined(ROSIE_HAS_LLAMA) || defined(ROSIE_HAS_MTMD)
    return &kGemmaLlmOps;
#else
    return NULL;
#endif
}
