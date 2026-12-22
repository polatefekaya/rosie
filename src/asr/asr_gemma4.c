/* Native unified Gemma 4 Audio ASR backend (ASR_BACKEND=gemma4 in build.conf).
 *
 * 100% standalone C17 single-model dictation engine with ZERO Whisper & ZERO Voxtype:
 *  - Shares ONE resident Gemma 4 model + audio mmproj (`volly_gemma_ctx`) across live preview,
 *    final single-pass audio->cleaned dictation, and Voice Edit!
 *  - Single PipeWire/Pulse mic stream feeds BOTH the 144 Hz HUD waveform AND live preview.
 *  - Normal dictation runs ONE single GPU pass (audio encode + cleaned token stream straight to HUD).
 *  - Voice Edit runs raw spoken-command transcription -> `llm->transform()` on the same resident model.
 *  - Incremental >26s quiet-valley background chunking keeps stop-to-paste instant even on 2-min rants.
 */
#include "asr.h"

#include "audio/audio.h"
#include "compositor/compositor.h"
#include "core/volly_audio_dsp.h"
#include "core/volly_gemma_ctx.h"
#include "core/volly_prompt.h"
#include "deliver.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define GEMMA_ASR_INIT_SECS          8
#define GEMMA_ASR_CHUNK_POLL_SAMPLES (VOX_AUDIO_SAMPLE_RATE / 5) /* 200 ms poll */

typedef struct {
    VoxConfig          cfg;
    VoxPaths           paths;
    VoxPreviewEngine  *preview;
    VoxAsrAudioLevelCb level_cb;
    void              *level_userdata;

    int                srv_fd;
    GIOChannel        *srv_chan;
    guint              srv_watch_id;
    guint              idle_timer_id;

    GMutex             lock;
    VoxAsrState        state;
    VoxAudioStream    *audio;
    float             *pcm;
    size_t             pcm_len;
    size_t             pcm_cap;
    size_t             max_samples;
    bool               limit_hit_queued;

    /* 3-zone smart pause-based background chunking (9-24s sentence pause, 24-32s aggressive breath, 32s cap). */
    size_t             committed_samples;
    size_t             last_chunk_check_samples;
    size_t             pending_split_sample;
    const char        *pending_split_reason;
    GString           *committed_text;
    char               last_sentence[200];
    bool               chunk_running;
    bool               chunk_queued;
    GThread           *chunk_worker;

    int64_t            last_activity_us;
    bool               model_unloaded_idle;

    atomic_bool        cancel_requested;
    atomic_bool        level_pending;
    atomic_int         level_lo_bits;
    atomic_int         level_hi_bits;
    atomic_int         level_db_bits;

    GThread           *worker;
    GThread           *preloader;
} GemmaAsrDaemon;

static GemmaAsrDaemon *g_local_daemon = NULL;

VoxAsrState vox_asr_parse_state(const char *s) {
    if (!s) return VOX_ASR_IDLE;
    if (g_ascii_strcasecmp(s, "recording") == 0)    return VOX_ASR_RECORDING;
    if (g_ascii_strcasecmp(s, "transcribing") == 0) return VOX_ASR_TRANSCRIBING;
    if (g_ascii_strcasecmp(s, "stopped") == 0)      return VOX_ASR_STOPPED;
    return VOX_ASR_IDLE;
}

static const char *state_to_str(VoxAsrState st) {
    switch (st) {
        case VOX_ASR_RECORDING:    return "recording";
        case VOX_ASR_TRANSCRIBING: return "transcribing";
        case VOX_ASR_STOPPED:      return "stopped";
        case VOX_ASR_IDLE:
        default:                   return "idle";
    }
}

static void clone_config_into(VoxConfig *dst, const VoxConfig *src) {
    vox_config_clear(dst);
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(dst, cfg_path, NULL, NULL);
    if (!src) return;
    dst->asr_max_duration_secs = src->asr_max_duration_secs;
    dst->asr_idle_unload_secs  = src->asr_idle_unload_secs;
    dst->llm_idle_unload_secs  = src->llm_idle_unload_secs;
    dst->asr_use_gpu           = src->asr_use_gpu;
    dst->asr_on_demand_loading = src->asr_on_demand_loading;
    dst->asr_restore_clipboard = src->asr_restore_clipboard;
}

static void daemon_set_state(GemmaAsrDaemon *d, VoxAsrState next) {
    g_mutex_lock(&d->lock);
    d->state = next;
    if (next == VOX_ASR_IDLE) {
        d->last_activity_us = g_get_monotonic_time();
    }
    g_mutex_unlock(&d->lock);
    vox_write_atomic(d->paths.state_file, state_to_str(next));
}

static gboolean deliver_audio_level_main(gpointer userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d) return G_SOURCE_REMOVE;
    atomic_store(&d->level_pending, false);

    if (d->level_cb) {
        int lo_b = atomic_load(&d->level_lo_bits);
        int hi_b = atomic_load(&d->level_hi_bits);
        int db_b = atomic_load(&d->level_db_bits);
        float lo = 0.0f, hi = 0.0f, db = -90.0f;
        memcpy(&lo, &lo_b, sizeof(float));
        memcpy(&hi, &hi_b, sizeof(float));
        memcpy(&db, &db_b, sizeof(float));
        d->level_cb(lo, hi, db, d->level_userdata);
    }
    return G_SOURCE_REMOVE;
}

static void gemma_stop_recording_local(GemmaAsrDaemon *d);
static gboolean on_chunk_trigger_main(gpointer userdata);

static gboolean on_max_duration_reached_main(gpointer userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (d) gemma_stop_recording_local(d);
    return G_SOURCE_REMOVE;
}

static void on_gemma_pcm(const float *samples, size_t count, void *userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d || !samples || count == 0) return;

    float lo = 0.0f, hi = 0.0f;
    double sum_sq = 0.0;
    for (size_t i = 0; i < count; i++) {
        float s = samples[i];
        if (s < lo) lo = s;
        if (s > hi) hi = s;
        sum_sq += (double)s * (double)s;
    }
    float rms = (float)sqrt(sum_sq / (double)count);
    float db  = (rms > 1e-6f) ? (float)(20.0 * log10((double)rms)) : -90.0f;

    if (d->preview && vox_preview_backend()->feed_pcm) {
        vox_preview_backend()->feed_pcm(d->preview, samples, count);
    }

    if (d->level_cb) {
        int lo_b = 0, hi_b = 0, db_b = 0;
        memcpy(&lo_b, &lo, sizeof(float));
        memcpy(&hi_b, &hi, sizeof(float));
        memcpy(&db_b, &db, sizeof(float));
        atomic_store(&d->level_lo_bits, lo_b);
        atomic_store(&d->level_hi_bits, hi_b);
        atomic_store(&d->level_db_bits, db_b);
        if (!atomic_exchange(&d->level_pending, true)) {
            g_idle_add(deliver_audio_level_main, d);
        }
    }

    bool hit_limit     = false;
    bool trigger_chunk = false;
    g_mutex_lock(&d->lock);
    if (d->state == VOX_ASR_RECORDING) {
        size_t avail = (d->pcm_len < d->max_samples) ? (d->max_samples - d->pcm_len) : 0;
        size_t take  = MIN(count, avail);
        if (take > 0) {
            if (d->pcm_len + take > d->pcm_cap) {
                size_t new_cap = d->pcm_cap ? d->pcm_cap * 2 : (size_t)(VOX_AUDIO_SAMPLE_RATE * GEMMA_ASR_INIT_SECS);
                while (new_cap < d->pcm_len + take) new_cap *= 2;
                if (new_cap > d->max_samples) new_cap = d->max_samples;
                d->pcm = g_renew(float, d->pcm, new_cap);
                d->pcm_cap = new_cap;
            }
            memcpy(d->pcm + d->pcm_len, samples, take * sizeof(float));
            d->pcm_len += take;
        }
        if (!d->chunk_running && !d->chunk_queued &&
            d->pcm_len > d->committed_samples &&
            d->pcm_len >= d->last_chunk_check_samples + GEMMA_ASR_CHUNK_POLL_SAMPLES) {
            d->last_chunk_check_samples = d->pcm_len;
            VollyChunkDecision cdec = volly_audio_chunker_check(
                d->pcm, d->pcm_len, d->committed_samples, VOX_AUDIO_SAMPLE_RATE, d->cfg.audio_noise_gate_db
            );
            if (cdec.should_split && cdec.split_sample > d->committed_samples) {
                d->pending_split_sample = cdec.split_sample;
                d->pending_split_reason = cdec.reason;
                d->chunk_queued         = true;
                trigger_chunk           = true;
            }
        }
        if (d->pcm_len >= d->max_samples && !d->limit_hit_queued) {
            d->limit_hit_queued = true;
            hit_limit = true;
        }
    }
    g_mutex_unlock(&d->lock);

    if (trigger_chunk) {
        g_idle_add(on_chunk_trigger_main, d);
    }
    if (hit_limit) {
        g_idle_add(on_max_duration_reached_main, d);
    }
}

static bool slice_has_speech(const float *pcm, size_t n, double gate_db) {
    if (!pcm || n < (size_t)(VOX_AUDIO_SAMPLE_RATE / 5)) return false;
    float min_rms = (float)pow(10.0, gate_db / 20.0) * 0.70f;
    const size_t frame = VOX_AUDIO_SAMPLE_RATE / 20; /* 50 ms */
    size_t active_frames = 0;
    for (size_t pos = 0; pos + frame <= n; pos += frame) {
        double sum_sq = 0.0;
        for (size_t i = 0; i < frame; i++) {
            double s = (double)pcm[pos + i];
            sum_sq += s * s;
        }
        float rms = (float)sqrt(sum_sq / (double)frame);
        if (rms >= min_rms) active_frames++;
    }
    return active_frames >= 3; /* >= 150 ms of speech */
}

static void on_gemma_stream_token(const char *partial_text, void *userdata) {
    const VoxPaths *paths = (const VoxPaths *)userdata;
    if (paths && partial_text && *partial_text) {
        vox_write_atomic(paths->stream_text, partial_text);
    }
}

typedef struct {
    GemmaAsrDaemon *daemon;
    float          *pcm;
    size_t          pcm_len;
    size_t          chunk_end;
    const char     *reason;
} ChunkJob;

static gpointer chunk_worker_thread(gpointer arg) {
    ChunkJob *job = (ChunkJob *)arg;
    GemmaAsrDaemon *d = job->daemon;

    VoxConfig cfg = {0};
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);

    g_autofree char *lang = vox_active_language(&d->paths, &cfg);
    char *sys_prompt = volly_llm_build_audio_dictation_prompt(&cfg, lang, "prose");

    double enc_ms = 0.0, tot_ms = 0.0;
    char *text = NULL;
    if (!atomic_load(&d->cancel_requested) && sys_prompt &&
        slice_has_speech(job->pcm, job->pcm_len, cfg.audio_noise_gate_db)) {
        VollyAudioDspOpts dopts = volly_audio_dsp_default_opts(cfg.audio_noise_gate_db);
        size_t dsp_len = 0;
        float *dsp_pcm = volly_audio_dsp_process(job->pcm, job->pcm_len, VOX_AUDIO_SAMPLE_RATE, &dopts, &dsp_len, NULL);
        const float *use_pcm = (dsp_pcm && dsp_len > 0) ? dsp_pcm : job->pcm;
        size_t       use_len = (dsp_pcm && dsp_len > 0) ? dsp_len : job->pcm_len;
        text = volly_gemma_generate_audio(
            &cfg,
            sys_prompt,
            "Transcribe and clean this dictation.",
            use_pcm,
            use_len,
            0.0f,
            384,
            &d->cancel_requested,
            false,
            NULL,
            NULL,
            &enc_ms,
            &tot_ms
        );
        free(dsp_pcm);
    }
    free(sys_prompt);

    g_mutex_lock(&d->lock);
    if (!atomic_load(&d->cancel_requested) && text && *text) {
        if (!d->committed_text) {
            d->committed_text = g_string_new(text);
        } else if (d->committed_text->len > 0) {
            char *stitched = volly_join_transcript_chunks(d->committed_text->str, text);
            if (stitched) {
                g_string_assign(d->committed_text, stitched);
                free(stitched);
            }
        } else {
            g_string_append(d->committed_text, text);
        }
        d->committed_samples = job->chunk_end;
        fprintf(stderr, "volly: gemma4 bg chunk [%s] done in %.0f ms (enc=%.0f ms, chunk=%.1fs, committed=%.1fs)\n",
                job->reason ? job->reason : "pause", tot_ms, enc_ms,
                (double)job->pcm_len / (double)VOX_AUDIO_SAMPLE_RATE,
                (double)job->chunk_end / (double)VOX_AUDIO_SAMPLE_RATE);
        fflush(stderr);
    } else if (!atomic_load(&d->cancel_requested)) {
        d->committed_samples = job->chunk_end;
    }
    d->chunk_running = false;
    g_mutex_unlock(&d->lock);

    free(text);
    vox_config_clear(&cfg);
    g_free(job->pcm);
    g_free(job);
    return NULL;
}

static gboolean on_chunk_trigger_main(gpointer userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d) return G_SOURCE_REMOVE;

    ChunkJob *job = NULL;
    g_mutex_lock(&d->lock);
    d->chunk_queued = false;
    if (d->state == VOX_ASR_RECORDING && !d->chunk_running) {
        size_t cut = d->pending_split_sample;
        if (cut > d->pcm_len) cut = d->pcm_len;
        if (cut > d->committed_samples) {
            size_t n = cut - d->committed_samples;
            job = g_new0(ChunkJob, 1);
            job->daemon    = d;
            job->pcm       = g_memdup2(d->pcm + d->committed_samples, n * sizeof(float));
            job->pcm_len   = n;
            job->chunk_end = cut;
            job->reason    = d->pending_split_reason;
            d->chunk_running = true;
        }
    }
    GThread *old_cw = NULL;
    if (job && d->chunk_worker) {
        old_cw = d->chunk_worker;
        d->chunk_worker = NULL;
    }
    g_mutex_unlock(&d->lock);

    if (old_cw) g_thread_join(old_cw);
    if (job) {
        d->chunk_worker = g_thread_new("volly-gemma-chunk", chunk_worker_thread, job);
    }
    return G_SOURCE_REMOVE;
}

typedef struct {
    GemmaAsrDaemon *daemon;
    float          *pcm;
    size_t          pcm_len;
    size_t          tail_start;
} TranscribeJob;

static gpointer transcribe_worker_thread(gpointer arg) {
    TranscribeJob *job = (TranscribeJob *)arg;
    GemmaAsrDaemon *d  = job->daemon;

    /* Wait for any in-flight background chunk first so committed_samples & committed_text are final. */
    g_mutex_lock(&d->lock);
    GThread *cw = d->chunk_worker;
    d->chunk_worker = NULL;
    g_mutex_unlock(&d->lock);
    if (cw) {
        g_thread_join(cw);
        g_mutex_lock(&d->lock);
        job->tail_start = d->committed_samples;
        g_mutex_unlock(&d->lock);
    }

    VoxConfig cfg = {0};
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);

    g_autofree char *lang = vox_active_language(&d->paths, &cfg);

    /* Check if this recording is Voice Edit (selection exists) so we transcribe the spoken instruction raw. */
    bool is_voice_edit = g_file_test(d->paths.edit_selection, G_FILE_TEST_EXISTS);

    VoxWindowContext wctx = {0};
    if (cfg.app_aware) {
        vox_compositor_query_active(&wctx);
    } else {
        wctx.profile = "prose";
    }

    /* Keep final dictation prompt static (no shifting window titles or prior sentences that can bleed
     * into 4B output or bust the System-Prompt KV Prefix Cache!).
     */
    char *sys_prompt = is_voice_edit
        ? volly_llm_build_audio_raw_prompt(&cfg, lang)
        : volly_llm_build_audio_dictation_prompt(&cfg, lang, wctx.profile);
    vox_compositor_clear(&wctx);

    double enc_ms = 0.0, tot_ms = 0.0;
    size_t tail_len = (job->pcm && job->pcm_len > job->tail_start) ? (job->pcm_len - job->tail_start) : 0;
    char *tail_text = NULL;
    if (!atomic_load(&d->cancel_requested) && sys_prompt && tail_len > 0 &&
        slice_has_speech(job->pcm + job->tail_start, tail_len, cfg.audio_noise_gate_db)) {
        VollyAudioDspOpts dopts = volly_audio_dsp_default_opts(cfg.audio_noise_gate_db);
        size_t dsp_len = 0;
        float *dsp_pcm = volly_audio_dsp_process(
            job->pcm + job->tail_start, tail_len, VOX_AUDIO_SAMPLE_RATE, &dopts, &dsp_len, NULL
        );
        const float *use_pcm = (dsp_pcm && dsp_len > 0) ? dsp_pcm : (job->pcm + job->tail_start);
        size_t       use_len = (dsp_pcm && dsp_len > 0) ? dsp_len : tail_len;
        tail_text = volly_gemma_generate_audio(
            &cfg,
            sys_prompt,
            is_voice_edit ? "Transcribe the instruction." : "Transcribe and clean this dictation.",
            use_pcm,
            use_len,
            0.0f,
            512,
            &d->cancel_requested,
            false,
            is_voice_edit ? NULL : on_gemma_stream_token,
            is_voice_edit ? NULL : &d->paths,
            &enc_ms,
            &tot_ms
        );
        free(dsp_pcm);
    }
    free(sys_prompt);

    g_autofree char *combined = NULL;
    g_mutex_lock(&d->lock);
    char *prefix = d->committed_text ? g_string_free(d->committed_text, FALSE) : NULL;
    d->committed_text    = NULL;
    d->committed_samples = 0;
    g_mutex_unlock(&d->lock);

    if (prefix && *prefix && tail_text && *tail_text) {
        char *stitched = volly_join_transcript_chunks(prefix, tail_text);
        combined = stitched ? g_strdup(stitched) : g_strdup_printf("%s %s", prefix, tail_text);
        free(stitched);
    } else if (prefix && *prefix) {
        combined = g_strdup(prefix);
    } else if (tail_text && *tail_text) {
        combined = g_strdup(tail_text);
    }
    g_free(prefix);
    free(tail_text);

    if (combined && *combined) {
        VollyGemmaLastStats gs;
        volly_gemma_get_last_stats(&gs);
        double tps = (gs.decode_ms > 0.1) ? ((double)gs.gen_tokens * 1000.0 / gs.decode_ms) : 0.0;
        double acc = (gs.spec_drafted > 0) ? (100.0 * (double)gs.spec_accepted / (double)gs.spec_drafted) : 0.0;
        fprintf(stderr, "volly: gemma4 done in %.0f ms (enc=%.0f ms, dec=%.0f ms @ %.1f tok/s, spec=%.0f%%, pfx=%zu, lang=%s, tail=%.1fs, chars=%zu)\n",
                tot_ms, enc_ms, gs.decode_ms, tps, acc, gs.prefix_cached_tokens,
                (lang && *lang) ? lang : "auto",
                (double)tail_len / (double)VOX_AUDIO_SAMPLE_RATE,
                strlen(combined));
        fflush(stderr);
        if (!is_voice_edit) {
            size_t cl = strlen(combined);
            const char *tail_p = (cl > 180) ? (combined + cl - 180) : combined;
            g_mutex_lock(&d->lock);
            g_strlcpy(d->last_sentence, tail_p, sizeof(d->last_sentence));
            g_mutex_unlock(&d->lock);
        }
    }

    g_free(job->pcm);
    g_free(job);

    if (!atomic_load(&d->cancel_requested)) {
        bool auto_submit = false;
        /* Off & Minimal finish in one audio pass (0 ms extra).
         * Faithful & Polished run a fast KV-cached text-to-text polish pass on the ALREADY-RESIDENT
         * Gemma 4 + MTP model (~150-240 ms) so grammar, proper-noun/OS casing (Windows/Linux),
         * multi-chunk seams, and terminal punctuation are genuinely polished!
         */
        bool skip_text_polish = is_voice_edit ||
            (cfg.cleanup_mode == VOLLY_CLEANUP_OFF || cfg.cleanup_mode == VOLLY_CLEANUP_MINIMAL);
        g_autofree char *final_text = vox_deliver_process_transcript_ex(
            &cfg, &d->paths, combined, skip_text_polish, &auto_submit
        );
        if (!atomic_load(&d->cancel_requested)) {
            if (final_text && *final_text) {
                size_t flen = strlen(final_text);
                bool looks_like_url = volly_str_starts_with(final_text, "http://") ||
                                      volly_str_starts_with(final_text, "https://");
                bool add_space = cfg.asr_trailing_space && !auto_submit && !is_voice_edit &&
                                 !looks_like_url && flen > 0 &&
                                 final_text[flen - 1] != ' ' && final_text[flen - 1] != '\n';
                g_autofree char *paste_text = add_space
                    ? g_strdup_printf("%s ", final_text)
                    : g_strdup(final_text);
                vox_compositor_set_submap("voxtype_suppress");
                vox_deliver_paste_wayland(paste_text, cfg.asr_restore_clipboard, false);
                vox_compositor_reset_submap();
                if (auto_submit) {
                    vox_deliver_send_return();
                }
            } else if (auto_submit) {
                vox_deliver_send_return();
            }
        }
    } else {
        g_unlink(d->paths.live_preview);
        g_unlink(d->paths.live_preview_json);
        g_unlink(d->paths.stream_text);
        g_unlink(d->paths.auto_submit);
    }

    vox_config_clear(&cfg);
    daemon_set_state(d, VOX_ASR_IDLE);
    return NULL;
}

static bool gemma_start_recording_local(GemmaAsrDaemon *d) {
    if (!d) return false;
    g_mutex_lock(&d->lock);
    if (d->state != VOX_ASR_IDLE) {
        g_mutex_unlock(&d->lock);
        return false;
    }
    if (d->worker) {
        GThread *old = d->worker;
        d->worker = NULL;
        g_mutex_unlock(&d->lock);
        g_thread_join(old);
        g_mutex_lock(&d->lock);
        if (d->state != VOX_ASR_IDLE) {
            g_mutex_unlock(&d->lock);
            return false;
        }
    }

    g_clear_pointer(&d->pcm, g_free);
    d->pcm_cap             = (size_t)(VOX_AUDIO_SAMPLE_RATE * GEMMA_ASR_INIT_SECS);
    d->pcm                 = g_new0(float, d->pcm_cap);
    d->pcm_len                  = 0;
    d->committed_samples        = 0;
    d->last_chunk_check_samples = 0;
    d->pending_split_sample     = 0;
    d->pending_split_reason     = NULL;
    if (d->committed_text) {
        g_string_free(d->committed_text, TRUE);
        d->committed_text = NULL;
    }
    d->chunk_running       = false;
    d->chunk_queued        = false;
    d->max_samples         = (size_t)d->cfg.asr_max_duration_secs * (size_t)VOX_AUDIO_SAMPLE_RATE;
    d->limit_hit_queued    = false;
    d->model_unloaded_idle = false;
    d->last_activity_us    = g_get_monotonic_time();
    d->state               = VOX_ASR_RECORDING;
    atomic_store(&d->cancel_requested, false);
    g_mutex_unlock(&d->lock);

    if (d->preview && d->cfg.preview_enabled && vox_preview_backend()->start_external) {
        vox_preview_backend()->start_external(d->preview, &d->cfg, &d->paths);
    }

    d->audio = vox_audio_backend()->start(on_gemma_pcm, d);
    if (!d->audio) {
        if (d->preview) vox_preview_backend()->stop(d->preview);
        g_mutex_lock(&d->lock);
        g_clear_pointer(&d->pcm, g_free);
        d->pcm_len = d->pcm_cap = 0;
        d->state = VOX_ASR_IDLE;
        g_mutex_unlock(&d->lock);
        return false;
    }

    vox_compositor_set_submap("voxtype_recording");
    vox_write_atomic(d->paths.state_file, "recording");
    return true;
}

static void gemma_stop_recording_local(GemmaAsrDaemon *d) {
    if (!d) return;
    g_mutex_lock(&d->lock);
    if (d->state != VOX_ASR_RECORDING) {
        g_mutex_unlock(&d->lock);
        return;
    }
    VoxAudioStream *aud = d->audio;
    d->audio = NULL;
    g_mutex_unlock(&d->lock);

    /* Preempt preview IMMEDIATELY (< 8 ms) before joining preview thread! */
    volly_gemma_set_preempt_preview(true);
    if (aud) vox_audio_backend()->stop(aud);
    if (d->preview) vox_preview_backend()->stop(d->preview);
    volly_gemma_set_preempt_preview(false);
    vox_compositor_reset_submap();

    TranscribeJob *job = g_new0(TranscribeJob, 1);
    job->daemon = d;

    g_mutex_lock(&d->lock);
    job->pcm        = d->pcm;
    job->pcm_len    = d->pcm_len;
    job->tail_start = d->committed_samples;
    d->pcm          = NULL;
    d->pcm_len      = 0;
    d->pcm_cap      = 0;
    d->state        = VOX_ASR_TRANSCRIBING;
    g_mutex_unlock(&d->lock);

    vox_write_atomic(d->paths.state_file, "transcribing");
    d->worker = g_thread_new("volly-gemma-asr", transcribe_worker_thread, job);
}

static void gemma_cancel_recording_local(GemmaAsrDaemon *d) {
    if (!d) return;
    atomic_store(&d->cancel_requested, true);
    volly_gemma_set_preempt_preview(true);

    g_mutex_lock(&d->lock);
    VoxAudioStream *aud = d->audio;
    d->audio = NULL;
    VoxAsrState prev = d->state;
    g_mutex_unlock(&d->lock);

    if (aud) vox_audio_backend()->stop(aud);
    if (d->preview) vox_preview_backend()->stop(d->preview);
    volly_gemma_set_preempt_preview(false);
    vox_compositor_reset_submap();

    if (prev == VOX_ASR_RECORDING) {
        g_mutex_lock(&d->lock);
        GThread *cw = d->chunk_worker;
        d->chunk_worker = NULL;
        g_clear_pointer(&d->pcm, g_free);
        d->pcm_len = d->pcm_cap = 0;
        d->committed_samples = 0;
        if (d->committed_text) {
            g_string_free(d->committed_text, TRUE);
            d->committed_text = NULL;
        }
        d->state = VOX_ASR_IDLE;
        d->last_activity_us = g_get_monotonic_time();
        g_mutex_unlock(&d->lock);
        if (cw) g_thread_join(cw);
        vox_write_atomic(d->paths.state_file, "idle");
    }
}

static void gemma_toggle_recording_local(GemmaAsrDaemon *d) {
    if (!d) return;
    g_mutex_lock(&d->lock);
    VoxAsrState st = d->state;
    g_mutex_unlock(&d->lock);

    if (st == VOX_ASR_RECORDING) {
        gemma_stop_recording_local(d);
    } else if (st == VOX_ASR_IDLE) {
        gemma_start_recording_local(d);
    }
}

static gboolean on_ctl_socket_accept(GIOChannel *src, GIOCondition cond, gpointer userdata) {
    (void)src;
    if (cond & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) return G_SOURCE_REMOVE;
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;

    for (;;) {
        int cfd = accept(d->srv_fd, NULL, NULL);
        if (cfd < 0) break;
        char buf[64] = {0};
        ssize_t n = read(cfd, buf, sizeof(buf) - 1);
        if (n > 0) {
            g_strstrip(buf);
            if (g_strcmp0(buf, "start") == 0)       gemma_start_recording_local(d);
            else if (g_strcmp0(buf, "stop") == 0)   gemma_stop_recording_local(d);
            else if (g_strcmp0(buf, "toggle") == 0) gemma_toggle_recording_local(d);
            else if (g_strcmp0(buf, "cancel") == 0) gemma_cancel_recording_local(d);
        }
        ssize_t ignored = write(cfd, "ok\n", 3);
        (void)ignored;
        close(cfd);
    }
    return G_SOURCE_CONTINUE;
}

static gpointer preloader_thread(gpointer arg) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)arg;
    if (!d || d->cfg.asr_on_demand_loading || d->cfg.llm_on_demand_loading) return NULL;
    if (volly_gemma_preload(&d->cfg, true)) {
        fprintf(stderr, "volly: unified Gemma 4 Audio preloaded (%s, gpu=%s)\n",
                d->cfg.llm_model ? d->cfg.llm_model : "gemma4:e4b",
                d->cfg.llm_use_gpu ? "on" : "off");
        fflush(stderr);
    }
    return NULL;
}

static gboolean on_idle_unload_tick(gpointer userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d) return G_SOURCE_REMOVE;

    int64_t now = g_get_monotonic_time();
    bool do_unload = false;
    int limit_s = d->cfg.asr_idle_unload_secs > 0 ? d->cfg.asr_idle_unload_secs : d->cfg.llm_idle_unload_secs;

    g_mutex_lock(&d->lock);
    if (limit_s > 0 && d->state == VOX_ASR_IDLE && d->last_activity_us > 0 && !d->model_unloaded_idle) {
        if ((now - d->last_activity_us) / 1000000LL >= limit_s) {
            d->model_unloaded_idle = true;
            do_unload = true;
        }
    }
    g_mutex_unlock(&d->lock);

    if (do_unload) {
        volly_gemma_unload();
        fprintf(stderr, "volly: idle VRAM auto-unload freed unified Gemma 4 Audio model\n");
    }
    return G_SOURCE_CONTINUE;
}

static void sync_idle_unload_timer(GemmaAsrDaemon *d) {
    bool need = (d->cfg.asr_idle_unload_secs > 0 || d->cfg.llm_idle_unload_secs > 0);
    if (need && !d->idle_timer_id) {
        d->idle_timer_id = g_timeout_add_seconds(10, on_idle_unload_tick, d);
    } else if (!need && d->idle_timer_id) {
        g_source_remove(d->idle_timer_id);
        d->idle_timer_id = 0;
    }
}

static void *gemma_daemon_start(
    const VoxConfig   *cfg,
    const VoxPaths    *paths,
    VoxPreviewEngine  *preview,
    VoxAsrAudioLevelCb level_cb,
    void              *level_userdata
) {
    GemmaAsrDaemon *d = g_new0(GemmaAsrDaemon, 1);
    g_mutex_init(&d->lock);
    vox_paths_init(&d->paths);
    (void)paths;
    clone_config_into(&d->cfg, cfg);
    d->preview          = preview;
    d->level_cb         = level_cb;
    d->level_userdata   = level_userdata;
    d->state            = VOX_ASR_IDLE;
    d->srv_fd           = -1;
    d->last_activity_us = g_get_monotonic_time();

    g_unlink(d->paths.ctl_sock);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd >= 0) {
        struct sockaddr_un addr = {0};
        addr.sun_family = AF_UNIX;
        g_strlcpy(addr.sun_path, d->paths.ctl_sock, sizeof(addr.sun_path));
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 && listen(fd, 16) == 0) {
            chmod(d->paths.ctl_sock, 0600);
            d->srv_fd   = fd;
            d->srv_chan = g_io_channel_unix_new(fd);
            g_io_channel_set_close_on_unref(d->srv_chan, TRUE);
            d->srv_watch_id = g_io_add_watch(d->srv_chan, G_IO_IN, on_ctl_socket_accept, d);
        } else {
            close(fd);
        }
    }

    vox_write_atomic(d->paths.state_file, "idle");
    g_local_daemon = d;
    sync_idle_unload_timer(d);

    if (!d->cfg.asr_on_demand_loading && !d->cfg.llm_on_demand_loading) {
        d->preloader = g_thread_new("volly-gemma-preload", preloader_thread, d);
    }
    return d;
}

static void gemma_daemon_reload(void *handle, const VoxConfig *cfg) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)handle;
    if (!d || !cfg) return;
    g_mutex_lock(&d->lock);
    clone_config_into(&d->cfg, cfg);
    g_mutex_unlock(&d->lock);
    sync_idle_unload_timer(d);
}

static void gemma_daemon_stop(void *handle) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)handle;
    if (!d) return;
    g_local_daemon = NULL;

    if (d->idle_timer_id) {
        g_source_remove(d->idle_timer_id);
        d->idle_timer_id = 0;
    }

    gemma_cancel_recording_local(d);

    if (d->srv_watch_id) {
        g_source_remove(d->srv_watch_id);
        d->srv_watch_id = 0;
    }
    if (d->srv_chan) {
        g_io_channel_shutdown(d->srv_chan, FALSE, NULL);
        g_io_channel_unref(d->srv_chan);
        d->srv_chan = NULL;
    }
    g_unlink(d->paths.ctl_sock);

    if (d->preloader) {
        g_thread_join(d->preloader);
        d->preloader = NULL;
    }
    if (d->chunk_worker) {
        g_thread_join(d->chunk_worker);
        d->chunk_worker = NULL;
    }
    if (d->worker) {
        g_thread_join(d->worker);
        d->worker = NULL;
    }
    if (d->committed_text) {
        g_string_free(d->committed_text, TRUE);
        d->committed_text = NULL;
    }

    volly_gemma_unload();
    g_clear_pointer(&d->pcm, g_free);
    vox_config_clear(&d->cfg);
    vox_paths_clear(&d->paths);
    g_mutex_clear(&d->lock);
    g_free(d);
}

/* ---- Control-socket IPC client for CLI processes (`volly toggle`, `volly cancel`, etc.) ---- */
static bool send_ctl_cmd(const char *cmd) {
    VoxPaths paths;
    vox_paths_init(&paths);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        vox_paths_clear(&paths);
        return false;
    }
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    g_strlcpy(addr.sun_path, paths.ctl_sock, sizeof(addr.sun_path));
    vox_paths_clear(&paths);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }
    size_t len = strlen(cmd);
    ssize_t nw = write(fd, cmd, len);
    char ack[16];
    ssize_t nr = read(fd, ack, sizeof(ack));
    (void)nr;
    close(fd);
    return (nw == (ssize_t)len);
}

static VoxAsrState gemma_get_state(const VoxPaths *paths) {
    if (g_local_daemon) {
        g_mutex_lock(&g_local_daemon->lock);
        VoxAsrState st = g_local_daemon->state;
        g_mutex_unlock(&g_local_daemon->lock);
        return st;
    }
    if (!paths) return VOX_ASR_IDLE;
    g_autofree char *raw = vox_read_trimmed(paths->state_file);
    return vox_asr_parse_state(raw);
}

static bool gemma_start_recording(void) {
    if (g_local_daemon) return gemma_start_recording_local(g_local_daemon);
    return send_ctl_cmd("start");
}

static bool gemma_stop_recording(void) {
    if (g_local_daemon) { gemma_stop_recording_local(g_local_daemon); return true; }
    return send_ctl_cmd("stop");
}

static bool gemma_toggle_recording(void) {
    if (g_local_daemon) { gemma_toggle_recording_local(g_local_daemon); return true; }
    return send_ctl_cmd("toggle");
}

static bool gemma_cancel_recording(void) {
    if (g_local_daemon) { gemma_cancel_recording_local(g_local_daemon); return true; }
    return send_ctl_cmd("cancel");
}

static int gemma_max_duration_secs(void) {
    if (g_local_daemon) return g_local_daemon->cfg.asr_max_duration_secs;
    VoxConfig cfg = {0};
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);
    int secs = cfg.asr_max_duration_secs;
    vox_config_clear(&cfg);
    return secs;
}

static bool gemma_set_language(const VoxPaths *paths, const char *lang) {
    if (!paths || !lang || !*lang) return false;
    return vox_write_atomic(paths->active_lang, lang);
}

static bool gemma_check_health(char *detail_out, size_t detail_cap) {
    VoxConfig cfg = {0};
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);
    bool ok = volly_gemma_audio_available(&cfg, detail_out, detail_cap);
    vox_config_clear(&cfg);
    return ok;
}

static const VoxAsrBackend kGemma4AsrBackend = {
    .name              = "gemma4",
    .get_state         = gemma_get_state,
    .start_recording   = gemma_start_recording,
    .stop_recording    = gemma_stop_recording,
    .toggle_recording  = gemma_toggle_recording,
    .cancel_recording  = gemma_cancel_recording,
    .max_duration_secs = gemma_max_duration_secs,
    .set_language      = gemma_set_language,
    .check_health      = gemma_check_health,
    .daemon_start      = gemma_daemon_start,
    .daemon_reload     = gemma_daemon_reload,
    .daemon_stop       = gemma_daemon_stop,
};

const VoxAsrBackend *vox_asr_backend(void) {
    return &kGemma4AsrBackend;
}
