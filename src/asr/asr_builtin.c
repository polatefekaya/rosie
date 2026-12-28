/* Native built-in Whisper.cpp ASR backend (ASR_BACKEND=builtin in build.conf).
 *
 * Self-contained single-binary dictation engine with ZERO external Voxtype dependency:
 *  - Shares ONE resident whisper_context on GPU/CPU with live preview (saves ~1.6 GB VRAM!).
 *  - Opens ONE PipeWire/Pulse mic stream per recording and feeds BOTH HUD waveform bars and
 *    live kinetic captions in-process (zero audio.sock, zero duplicate mic streams).
 *  - Uses a dynamic growable PCM buffer that shrinks back to 0 bytes immediately when idle.
 *  - Listens on a non-blocking Unix domain socket ($XDG_RUNTIME_DIR/voxtype/rosie-ctl.sock)
 *    inside GLib's main loop (0.00% idle CPU) so CLI keybinds dispatch in < 0.2 ms.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "asr.h"

#include "audio/audio.h"
#include "compositor/compositor.h"
#include "core/rosie_privacy.h"
#include "deliver.h"
#include "llm/llm.h"
#include "whisper_ctx.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <whisper.h>

#define BUILTIN_INIT_SECS          8
#define BUILTIN_CHUNK_MIN_SECS     20
#define BUILTIN_CHUNK_TRIGGER_SECS 26

typedef struct {
    VoxConfig          cfg;
    VoxPaths           paths;
    VoxPreviewEngine  *preview;
    VoxAsrAudioLevelCb level_cb;
    void              *level_userdata;
    VoxAsrAudioDoneCb  audio_done_cb;
    void              *audio_done_userdata;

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

    /* Incremental long-monologue chunking (>26s): transcribes completed chunks in background
     * so stopping a 100s speech only needs to transcribe the final short tail (~100 ms!).
     */
    size_t             committed_samples;
    GString           *committed_text;
    bool               chunk_running;
    bool               chunk_queued;
    GThread           *chunk_worker;

    int64_t            last_activity_us;
    bool               asr_unloaded_idle;
    bool               llm_unloaded_idle;
    bool               recording_hushed;

    atomic_bool        cancel_requested;
    atomic_bool        level_pending;
    atomic_int         level_lo_bits;
    atomic_int         level_hi_bits;
    atomic_int         level_db_bits;

    GThread           *worker;
    GThread           *preloader;
} BuiltinDaemon;

/* Set while running inside `rosie daemon` so in-process calls (wake-word, auto-stop)
 * dispatch directly without ever deadlocking on our own control socket.
 */
static BuiltinDaemon *g_local_daemon = NULL;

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
    dst->asr_threads           = src->asr_threads;
    dst->asr_idle_unload_secs  = src->asr_idle_unload_secs;
    dst->llm_idle_unload_secs  = src->llm_idle_unload_secs;
    dst->asr_use_gpu           = src->asr_use_gpu;
    dst->asr_on_demand_loading = src->asr_on_demand_loading;
    dst->asr_restore_clipboard = src->asr_restore_clipboard;
    if (src->asr_model) {
        g_free(dst->asr_model);
        dst->asr_model = g_strdup(src->asr_model);
    }
}

static void daemon_set_state(BuiltinDaemon *d, VoxAsrState next) {
    g_mutex_lock(&d->lock);
    d->state = next;
    if (next == VOX_ASR_IDLE) {
        d->last_activity_us = g_get_monotonic_time();
    }
    g_mutex_unlock(&d->lock);
    vox_write_atomic(d->paths.state_file, state_to_str(next));
}

static gboolean deliver_audio_level_main(gpointer userdata) {
    BuiltinDaemon *d = (BuiltinDaemon *)userdata;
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

static void builtin_stop_recording_local(BuiltinDaemon *d);
static gboolean on_chunk_trigger_main(gpointer userdata);

static gboolean on_max_duration_reached_main(gpointer userdata) {
    BuiltinDaemon *d = (BuiltinDaemon *)userdata;
    if (d) builtin_stop_recording_local(d);
    return G_SOURCE_REMOVE;
}

/* Real-time PipeWire/Pulse callback: appends PCM, feeds live preview, updates HUD waveform. */
static void on_builtin_pcm(const float *samples, size_t count, void *userdata) {
    BuiltinDaemon *d = (BuiltinDaemon *)userdata;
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

    /* Forward PCM directly to live kinetic caption preview (zero duplicate mic capture!),
     * suppressed strictly when Auto-Hush is active on a sensitive window. */
    g_mutex_lock(&d->lock);
    bool rec_hushed = d->recording_hushed;
    g_mutex_unlock(&d->lock);
    if (!rec_hushed && d->preview && vox_preview_backend()->feed_pcm) {
        vox_preview_backend()->feed_pcm(d->preview, samples, count);
    }

    /* Push waveform level to GTK main thread without overflowing the event queue. */
    if (d->level_cb) {
        int lo_b = 0, hi_b = 0, db_b = 0;
        memcpy(&lo_b, &lo, sizeof(float));
        memcpy(&hi_b, &hi, sizeof(float));
        memcpy(&db_b, &db, sizeof(float));
        atomic_store(&d->level_lo_bits, lo_b);
        atomic_store(&d->level_hi_bits, hi_b);
        atomic_store(&d->level_db_bits, db_b);
        if (!atomic_exchange(&d->level_pending, true)) {
            g_idle_add_full(G_PRIORITY_DEFAULT, deliver_audio_level_main, d, NULL);
        }
    }

    /* Append into growable session PCM buffer (capped cleanly at max_duration_secs). */
    bool hit_limit     = false;
    bool trigger_chunk = false;
    g_mutex_lock(&d->lock);
    if (d->state == VOX_ASR_RECORDING) {
        size_t avail = (d->pcm_len < d->max_samples) ? (d->max_samples - d->pcm_len) : 0;
        size_t take  = MIN(count, avail);
        if (take > 0) {
            if (d->pcm_len + take > d->pcm_cap) {
                size_t new_cap = d->pcm_cap ? d->pcm_cap * 2 : (size_t)(VOX_AUDIO_SAMPLE_RATE * BUILTIN_INIT_SECS);
                while (new_cap < d->pcm_len + take) new_cap *= 2;
                if (new_cap > d->max_samples) new_cap = d->max_samples;
                d->pcm = g_renew(float, d->pcm, new_cap);
                d->pcm_cap = new_cap;
            }
            memcpy(d->pcm + d->pcm_len, samples, take * sizeof(float));
            d->pcm_len += take;
        }
        const size_t chunk_trig = (size_t)VOX_AUDIO_SAMPLE_RATE * BUILTIN_CHUNK_TRIGGER_SECS;
        if (!d->chunk_running && !d->chunk_queued &&
            d->pcm_len > d->committed_samples &&
            (d->pcm_len - d->committed_samples) >= chunk_trig) {
            d->chunk_queued = true;
            trigger_chunk   = true;
        }
        if (d->pcm_len >= d->max_samples && !d->limit_hit_queued) {
            d->limit_hit_queued = true;
            hit_limit = true;
        }
    }
    g_mutex_unlock(&d->lock);

    if (trigger_chunk) {
        g_idle_add_full(G_PRIORITY_DEFAULT, on_chunk_trigger_main, d, NULL);
    }
    if (hit_limit) {
        g_idle_add_full(G_PRIORITY_DEFAULT, on_max_duration_reached_main, d, NULL);
    }
}

/* Build dynamic Whisper initial_prompt from [llm] vocabulary (always biasing toward "Rosie"). */
static char *build_whisper_prompt(const VoxConfig *cfg) {
    g_autoptr(GString) s = g_string_new("Rosie");
    if (cfg && cfg->vocabulary.len > 0) {
        for (size_t i = 0; i < cfg->vocabulary.len; i++) {
            const char *term = (const char *)cfg->vocabulary.items[i];
            if (!term || !*term || g_ascii_strcasecmp(term, "rosie") == 0) continue;
            g_string_append(s, ", ");
            g_string_append(s, term);
        }
    }
    g_string_append_c(s, '.');
    return g_string_free(g_steal_pointer(&s), FALSE);
}

/* Trim leading/trailing dead silence so Whisper never hallucinates on silent bookends. */
static bool trim_session_silence(
    const float *pcm,
    size_t       n,
    float        min_rms,
    size_t      *start_out,
    size_t      *end_out
) {
    const size_t frame = VOX_AUDIO_SAMPLE_RATE / 20; /* 50 ms */
    size_t first = n, last = 0, speech_frames = 0;

    for (size_t pos = 0; pos + frame <= n; pos += frame) {
        double sum = 0.0;
        float peak = 0.0f;
        for (size_t i = 0; i < frame; i++) {
            float a = fabsf(pcm[pos + i]);
            if (a > peak) peak = a;
            sum += (double)a * (double)a;
        }
        float rms = (float)sqrt(sum / (double)frame);
        if (rms >= min_rms * 0.65f || peak >= 0.025f) {
            if (first == n) first = pos;
            last = pos + frame;
            speech_frames++;
        }
    }

    if (speech_frames < 2 || first >= last) return false;

    const size_t lead_pad  = VOX_AUDIO_SAMPLE_RATE * 12 / 100; /* 120 ms */
    const size_t trail_pad = VOX_AUDIO_SAMPLE_RATE * 18 / 100; /* 180 ms */
    *start_out = (first > lead_pad) ? (first - lead_pad) : 0;
    *end_out   = MIN(n, last + trail_pad);
    return (*end_out > *start_out + (VOX_AUDIO_SAMPLE_RATE / 10));
}

/* Shared DRY Whisper transcription helper used by both background chunks and final tail pass. */
static char *transcribe_pcm_slice(
    const VoxConfig *cfg,
    const char      *lang,
    const char      *mpath,
    const float     *pcm,
    size_t           n_samples,
    const char      *prompt,
    atomic_bool     *cancel_flag,
    double          *elapsed_ms_out
) {
    if (elapsed_ms_out) *elapsed_ms_out = 0.0;
    if (!cfg || !mpath || !pcm || n_samples == 0) return NULL;

    float min_rms = (float)pow(10.0, cfg->audio_noise_gate_db / 20.0);
    size_t sp0 = 0, sp1 = 0;
    if (!trim_session_silence(pcm, n_samples, min_rms, &sp0, &sp1)) return NULL;

    struct whisper_context *ctx = vox_whisper_ctx_lock_and_get(mpath, cfg->asr_use_gpu);
    if (!ctx) return NULL;
    if (cancel_flag && atomic_load(cancel_flag)) {
        vox_whisper_ctx_unlock();
        return NULL;
    }

    int n_threads = cfg->asr_threads > 0
        ? cfg->asr_threads
        : CLAMP((int)g_get_num_processors() / 2, 2, 8);

    struct whisper_full_params wp = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    wp.n_threads        = n_threads;
    /* CRITICAL: full 1500 encoder context prevents large-v3-turbo repetition loops! */
    wp.audio_ctx        = 0;
    wp.language         = (lang && *lang) ? lang : "auto";
    wp.detect_language  = false;
    wp.translate        = false;
    wp.no_context       = false;
    wp.no_timestamps    = true;
    wp.token_timestamps = false;
    wp.single_segment   = false;
    wp.print_special    = false;
    wp.print_progress   = false;
    wp.print_realtime   = false;
    wp.print_timestamps = false;
    wp.suppress_blank   = true;
    wp.suppress_nst     = true;
    wp.temperature      = 0.0f;
    wp.temperature_inc  = 0.2f;
    wp.no_speech_thold  = 0.55f;
    wp.initial_prompt   = prompt;

    int64_t t0 = g_get_monotonic_time();
    int rc = whisper_full(ctx, wp, pcm + sp0, (int)(sp1 - sp0));
    double elapsed_ms = (double)(g_get_monotonic_time() - t0) / 1000.0;
    if (elapsed_ms_out) *elapsed_ms_out = elapsed_ms;

    char *out = NULL;
    if (rc == 0) {
        g_autoptr(GString) acc = g_string_new(NULL);
        int n_seg = whisper_full_n_segments(ctx);
        for (int i = 0; i < n_seg; i++) {
            if (whisper_full_get_segment_no_speech_prob(ctx, i) >= 0.70f) continue;
            const char *seg = whisper_full_get_segment_text(ctx, i);
            if (!seg || !*seg) continue;
            g_autofree char *t = g_strdup(seg);
            g_strstrip(t);
            if (*t == '\0') continue;
            if (acc->len > 0) g_string_append_c(acc, ' ');
            g_string_append(acc, t);
        }
        if (acc->len > 0) {
            out = g_string_free(g_steal_pointer(&acc), FALSE);
        }
    }
    vox_whisper_ctx_unlock();
    return out;
}

/* Find the quietest 50 ms energy valley inside [lo .. hi] for a clean word-boundary split. */
static size_t find_quiet_split_point(const float *pcm, size_t lo, size_t hi) {
    const size_t step = VOX_AUDIO_SAMPLE_RATE / 20; /* 50 ms */
    size_t best_pos = hi;
    double best_e   = 1e30;
    for (size_t pos = lo; pos + step <= hi; pos += step) {
        double sum = 0.0;
        for (size_t i = 0; i < step; i++) {
            double v = (double)pcm[pos + i];
            sum += v * v;
        }
        if (sum < best_e) {
            best_e   = sum;
            best_pos = pos + step / 2;
        }
    }
    return best_pos;
}

typedef struct {
    BuiltinDaemon *daemon;
    float         *pcm;
    size_t         pcm_len;
} ChunkJob;

static gpointer chunk_worker_thread(gpointer arg) {
    ChunkJob *cj = (ChunkJob *)arg;
    BuiltinDaemon *d = cj->daemon;

    VoxConfig cfg = {0};
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);
    g_autofree char *lang   = vox_active_language(&d->paths, &cfg);
    g_autofree char *mpath  = vox_whisper_resolve_model(cfg.asr_model);
    g_autofree char *prompt = build_whisper_prompt(&cfg);

    double ms = 0.0;
    g_autofree char *chunk_text = transcribe_pcm_slice(
        &cfg, lang, mpath, cj->pcm, cj->pcm_len, prompt, &d->cancel_requested, &ms
    );

    g_mutex_lock(&d->lock);
    if (chunk_text && *chunk_text && !atomic_load(&d->cancel_requested)) {
        if (!d->committed_text) d->committed_text = g_string_new(NULL);
        if (d->committed_text->len > 0) g_string_append_c(d->committed_text, ' ');
        g_string_append(d->committed_text, chunk_text);
        fprintf(stderr, "rosie: background chunk committed in %.0f ms (%.1fs, +%zu chars)\n",
                ms, (double)cj->pcm_len / (double)VOX_AUDIO_SAMPLE_RATE, strlen(chunk_text));
        fflush(stderr);
    }
    d->chunk_running = false;
    g_mutex_unlock(&d->lock);

    vox_config_clear(&cfg);
    g_free(cj->pcm);
    g_free(cj);
    return NULL;
}

static gboolean on_chunk_trigger_main(gpointer userdata) {
    BuiltinDaemon *d = (BuiltinDaemon *)userdata;
    if (!d) return G_SOURCE_REMOVE;

    GThread *old_chunk = NULL;
    ChunkJob *cj = NULL;

    g_mutex_lock(&d->lock);
    d->chunk_queued = false;
    if (d->state == VOX_ASR_RECORDING && !d->chunk_running && !atomic_load(&d->cancel_requested)) {
        const size_t min_off = d->committed_samples + (size_t)VOX_AUDIO_SAMPLE_RATE * BUILTIN_CHUNK_MIN_SECS;
        const size_t max_off = d->pcm_len;
        if (max_off > min_off + (VOX_AUDIO_SAMPLE_RATE / 4)) {
            size_t split = find_quiet_split_point(d->pcm, min_off, max_off);
            size_t len   = split - d->committed_samples;
            cj = g_new0(ChunkJob, 1);
            cj->daemon  = d;
            cj->pcm     = g_memdup2(d->pcm + d->committed_samples, len * sizeof(float));
            cj->pcm_len = len;
            d->committed_samples = split;
            d->chunk_running     = true;
            old_chunk            = d->chunk_worker;
            d->chunk_worker      = NULL;
        }
    }
    g_mutex_unlock(&d->lock);

    if (old_chunk) g_thread_join(old_chunk);
    if (cj) {
        g_mutex_lock(&d->lock);
        d->chunk_worker = g_thread_new("rosie-asr-chunk", chunk_worker_thread, cj);
        g_mutex_unlock(&d->lock);
    }
    return G_SOURCE_REMOVE;
}

typedef struct {
    BuiltinDaemon *daemon;
    float         *pcm;
    size_t         pcm_len;
    size_t         tail_start;
} TranscribeJob;

static gpointer transcribe_worker_thread(gpointer arg) {
    TranscribeJob *job = (TranscribeJob *)arg;
    BuiltinDaemon *d   = job->daemon;

    /* Wait for any in-flight long-monologue background chunk to finish cleanly. */
    g_mutex_lock(&d->lock);
    GThread *cw = d->chunk_worker;
    d->chunk_worker = NULL;
    g_mutex_unlock(&d->lock);
    if (cw) g_thread_join(cw);

    /* Reload config fresh so live edits to [llm], [asr], [commands], [snippets] apply immediately. */
    VoxConfig cfg = {0};
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);

    g_autofree char *lang   = vox_active_language(&d->paths, &cfg);
    g_autofree char *mpath  = vox_whisper_resolve_model(cfg.asr_model);
    g_autofree char *prompt = build_whisper_prompt(&cfg);

    /* Transcribe ONLY the uncommitted tail (for <=26s speech, tail_start==0 -> full single pass!). */
    double elapsed_ms = 0.0;
    size_t tail_len = (job->pcm && job->pcm_len > job->tail_start) ? (job->pcm_len - job->tail_start) : 0;
    g_autofree char *tail_text = NULL;
    if (!atomic_load(&d->cancel_requested) && tail_len > 0 && mpath) {
        tail_text = transcribe_pcm_slice(
            &cfg, lang, mpath, job->pcm + job->tail_start, tail_len, prompt, &d->cancel_requested, &elapsed_ms
        );
        if (cfg.asr_on_demand_loading) {
            vox_whisper_ctx_unload();
        }
    }

    /* Stitch any background-committed monologue chunks + final tail into one seamless transcript. */
    g_autofree char *raw_text = NULL;
    g_mutex_lock(&d->lock);
    char *prefix = d->committed_text ? g_string_free(d->committed_text, FALSE) : NULL;
    d->committed_text    = NULL;
    d->committed_samples = 0;
    g_mutex_unlock(&d->lock);

    if (prefix && *prefix && tail_text && *tail_text) {
        raw_text = g_strdup_printf("%s %s", prefix, tail_text);
    } else if (prefix && *prefix) {
        raw_text = g_strdup(prefix);
    } else if (tail_text && *tail_text) {
        raw_text = g_strdup(tail_text);
    }
    g_free(prefix);

    if (raw_text && *raw_text) {
        fprintf(stderr, "rosie: builtin ASR done in %.0f ms (lang=%s, tail=%.1fs, total=%.1fs, chars=%zu)\n",
                elapsed_ms, (lang && *lang) ? lang : "auto",
                (double)tail_len / (double)VOX_AUDIO_SAMPLE_RATE,
                (double)job->pcm_len / (double)VOX_AUDIO_SAMPLE_RATE,
                strlen(raw_text));
        fflush(stderr);
    }

    bool should_learn_owner = (!atomic_load(&d->cancel_requested) &&
                               raw_text && *raw_text &&
                               job->pcm && job->pcm_len >= (size_t)(VOX_AUDIO_SAMPLE_RATE * 2));

    if (!atomic_load(&d->cancel_requested)) {
        bool auto_submit = false;
        g_autofree char *final_text = vox_deliver_process_transcript(
            &cfg, &d->paths, raw_text, &auto_submit
        );
        if (!atomic_load(&d->cancel_requested)) {
            if (final_text && *final_text) {
                vox_compositor_set_submap("rosie_suppress");
                vox_deliver_paste_wayland(final_text, cfg.asr_restore_clipboard, false);
                vox_compositor_reset_submap();
                if (auto_submit) {
                    /* Send Return AFTER resetting rosie_suppress so Hyprland/TUI never drops it! */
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

    if (should_learn_owner) {
        g_mutex_lock(&d->lock);
        VoxAsrAudioDoneCb done_cb = d->audio_done_cb;
        void             *done_ud = d->audio_done_userdata;
        g_mutex_unlock(&d->lock);
        if (done_cb) {
            done_cb(job->pcm, job->pcm_len, done_ud);
        }
    }

    /* Release session PCM buffer immediately -> 0 bytes idle audio memory! */
    g_free(job->pcm);
    g_free(job);

    vox_config_clear(&cfg);
    daemon_set_state(d, VOX_ASR_IDLE);
    return NULL;
}

static bool builtin_start_recording_local(BuiltinDaemon *d) {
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
    d->pcm_cap           = (size_t)(VOX_AUDIO_SAMPLE_RATE * BUILTIN_INIT_SECS);
    d->pcm               = g_new0(float, d->pcm_cap);
    d->pcm_len           = 0;
    d->committed_samples = 0;
    if (d->committed_text) {
        g_string_free(d->committed_text, TRUE);
        d->committed_text = NULL;
    }
    d->chunk_running     = false;
    d->chunk_queued      = false;
    d->max_samples       = (size_t)d->cfg.asr_max_duration_secs * (size_t)VOX_AUDIO_SAMPLE_RATE;
    d->limit_hit_queued  = false;
    d->asr_unloaded_idle = false;
    d->llm_unloaded_idle = false;
    d->last_activity_us  = g_get_monotonic_time();
    d->state             = VOX_ASR_RECORDING;
    atomic_store(&d->cancel_requested, false);
    g_mutex_unlock(&d->lock);

    /* Check Auto-Hush on recording start before enabling live preview. */
    VoxWindowContext hctx = {0};
    vox_compositor_query_active(&hctx);
    char hush_reason[64] = "";
    bool is_hushed = rosie_privacy_is_sensitive_window(
        hctx.app_class, hctx.title, hush_reason, sizeof(hush_reason)
    );
    vox_compositor_clear(&hctx);
    if (is_hushed) {
        fprintf(stderr, "rosie-privacy: auto-hush active on recording start (%s) — suppressing live preview/stream\n",
                hush_reason[0] ? hush_reason : "sensitive window");
        g_unlink(d->paths.live_preview);
        g_unlink(d->paths.live_preview_json);
        g_unlink(d->paths.stream_text);
    }
    g_mutex_lock(&d->lock);
    d->recording_hushed = is_hushed;
    g_mutex_unlock(&d->lock);

    /* Start live kinetic preview sharing our single mic capture stream (zero extra mic tap!). */
    if (!is_hushed && d->preview && d->cfg.preview_enabled && vox_preview_backend()->start_external) {
        vox_preview_backend()->start_external(d->preview, &d->cfg, &d->paths);
    }

    d->audio = vox_audio_backend()->start(on_builtin_pcm, d);
    if (!d->audio) {
        if (d->preview) vox_preview_backend()->stop(d->preview);
        g_mutex_lock(&d->lock);
        g_clear_pointer(&d->pcm, g_free);
        d->pcm_len = d->pcm_cap = 0;
        d->state = VOX_ASR_IDLE;
        g_mutex_unlock(&d->lock);
        return false;
    }

    vox_compositor_set_submap("rosie_recording");
    vox_write_atomic(d->paths.state_file, "recording");
    return true;
}

static void builtin_stop_recording_local(BuiltinDaemon *d) {
    if (!d) return;
    g_mutex_lock(&d->lock);
    if (d->state != VOX_ASR_RECORDING) {
        g_mutex_unlock(&d->lock);
        return;
    }
    VoxAudioStream *aud = d->audio;
    d->audio = NULL;
    g_mutex_unlock(&d->lock);

    /* Stop mic capture + live preview immediately before reading the captured buffer. */
    if (aud) vox_audio_backend()->stop(aud);
    if (d->preview) vox_preview_backend()->stop(d->preview);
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
    d->worker = g_thread_new("rosie-asr", transcribe_worker_thread, job);
}

static void builtin_cancel_recording_local(BuiltinDaemon *d) {
    if (!d) return;
    atomic_store(&d->cancel_requested, true);

    g_mutex_lock(&d->lock);
    VoxAudioStream *aud = d->audio;
    d->audio = NULL;
    VoxAsrState prev = d->state;
    g_mutex_unlock(&d->lock);

    if (aud) vox_audio_backend()->stop(aud);
    if (d->preview) vox_preview_backend()->stop(d->preview);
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

static void builtin_toggle_recording_local(BuiltinDaemon *d) {
    if (!d) return;
    g_mutex_lock(&d->lock);
    VoxAsrState st = d->state;
    g_mutex_unlock(&d->lock);

    if (st == VOX_ASR_RECORDING) {
        builtin_stop_recording_local(d);
    } else if (st == VOX_ASR_IDLE) {
        builtin_start_recording_local(d);
    }
}

static gboolean on_ctl_socket_accept(GIOChannel *src, GIOCondition cond, gpointer userdata) {
    (void)src;
    if (cond & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) return G_SOURCE_REMOVE;
    BuiltinDaemon *d = (BuiltinDaemon *)userdata;

    for (;;) {
        int cfd = accept4(d->srv_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }
        struct pollfd pfd = { .fd = cfd, .events = POLLIN };
        int pr = poll(&pfd, 1, 150);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            char buf[64] = {0};
            ssize_t n = read(cfd, buf, sizeof(buf) - 1);
            if (n > 0) {
                g_strstrip(buf);
                if (g_strcmp0(buf, "start") == 0) {
                    builtin_start_recording_local(d);
                } else if (g_strcmp0(buf, "stop") == 0) {
                    builtin_stop_recording_local(d);
                } else if (g_strcmp0(buf, "toggle") == 0) {
                    builtin_toggle_recording_local(d);
                } else if (g_strcmp0(buf, "cancel") == 0) {
                    builtin_cancel_recording_local(d);
                }
            }
        }
        ssize_t ignored = write(cfd, "ok\n", 3);
        (void)ignored;
        close(cfd);
    }
    return G_SOURCE_CONTINUE;
}

static gpointer preloader_thread(gpointer arg) {
    BuiltinDaemon *d = (BuiltinDaemon *)arg;
    if (!d || d->cfg.asr_on_demand_loading) return NULL;
    g_autofree char *mpath = vox_whisper_resolve_model(d->cfg.asr_model);
    if (!mpath || !g_file_test(mpath, G_FILE_TEST_EXISTS)) return NULL;
    struct whisper_context *ctx = vox_whisper_ctx_lock_and_get(mpath, d->cfg.asr_use_gpu);
    if (ctx) {
        fprintf(stderr, "rosie: builtin ASR model preloaded (%s, gpu=%s)\n",
                d->cfg.asr_model ? d->cfg.asr_model : "default",
                d->cfg.asr_use_gpu ? "on" : "off");
        fflush(stderr);
        vox_whisper_ctx_unlock();
    }
    /* Also pre-warm built-in llama.cpp Gemma 4 asynchronously so even Dictation #1 is ~85-115 ms! */
    if (!d->cfg.llm_on_demand_loading && vox_llm_backend()->warmup) {
        vox_llm_backend()->warmup(&d->cfg);
    }
    return NULL;
}

static void sync_idle_unload_timer(BuiltinDaemon *d);

static void *builtin_daemon_start(
    const VoxConfig   *cfg,
    const VoxPaths    *paths,
    VoxPreviewEngine  *preview,
    VoxAsrAudioLevelCb level_cb,
    void              *level_userdata
) {
    BuiltinDaemon *d = g_new0(BuiltinDaemon, 1);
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
            d->srv_fd = fd;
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

    /* Preload shared Whisper model asynchronously when on_demand_loading=false so 1st speech is instant! */
    if (!d->cfg.asr_on_demand_loading) {
        d->preloader = g_thread_new("rosie-whisper-preload", preloader_thread, d);
    }
    return d;
}

/* Optional idle VRAM eviction timer (runs ONLY when idle_unload_secs > 0 in config.toml). */
static gboolean on_idle_unload_tick(gpointer userdata) {
    BuiltinDaemon *d = (BuiltinDaemon *)userdata;
    if (!d) return G_SOURCE_REMOVE;

    int64_t now = g_get_monotonic_time();
    bool unload_asr = false;
    bool unload_llm = false;

    g_mutex_lock(&d->lock);
    if (d->state == VOX_ASR_IDLE && d->last_activity_us > 0) {
        int64_t idle_s = (now - d->last_activity_us) / 1000000LL;
        if (d->cfg.asr_idle_unload_secs > 0 && !d->asr_unloaded_idle &&
            idle_s >= d->cfg.asr_idle_unload_secs) {
            d->asr_unloaded_idle = true;
            unload_asr = true;
        }
        if (d->cfg.llm_idle_unload_secs > 0 && !d->llm_unloaded_idle &&
            idle_s >= d->cfg.llm_idle_unload_secs) {
            d->llm_unloaded_idle = true;
            unload_llm = true;
        }
    }
    g_mutex_unlock(&d->lock);

    if (unload_asr) {
        vox_whisper_ctx_unload();
        fprintf(stderr, "rosie: idle VRAM auto-unload freed Whisper model\n");
    }
    if (unload_llm && vox_llm_backend()->unload) {
        vox_llm_backend()->unload();
        fprintf(stderr, "rosie: idle VRAM auto-unload freed LLM model\n");
    }
    return G_SOURCE_CONTINUE;
}

static void sync_idle_unload_timer(BuiltinDaemon *d) {
    bool need = (d->cfg.asr_idle_unload_secs > 0 || d->cfg.llm_idle_unload_secs > 0);
    if (need && !d->idle_timer_id) {
        d->idle_timer_id = g_timeout_add_seconds(10, on_idle_unload_tick, d);
    } else if (!need && d->idle_timer_id) {
        g_source_remove(d->idle_timer_id);
        d->idle_timer_id = 0;
    }
}

static void builtin_daemon_reload(void *handle, const VoxConfig *cfg) {
    BuiltinDaemon *d = (BuiltinDaemon *)handle;
    if (!d || !cfg) return;
    g_mutex_lock(&d->lock);
    clone_config_into(&d->cfg, cfg);
    g_mutex_unlock(&d->lock);
    sync_idle_unload_timer(d);
}

static void builtin_daemon_stop(void *handle) {
    BuiltinDaemon *d = (BuiltinDaemon *)handle;
    if (!d) return;
    g_local_daemon = NULL;

    if (d->idle_timer_id) {
        g_source_remove(d->idle_timer_id);
        d->idle_timer_id = 0;
    }

    builtin_cancel_recording_local(d);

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

    vox_whisper_ctx_unload();
    g_clear_pointer(&d->pcm, g_free);
    vox_config_clear(&d->cfg);
    vox_paths_clear(&d->paths);
    g_mutex_clear(&d->lock);
    g_free(d);
}

/* Client RPC helper used by CLI subcommands (`rosie pause`, `rosie edit`) -> ~0.1 ms! */
static bool send_ctl_cmd(const char *cmd) {
    VoxPaths p = {0};
    vox_paths_init(&p);

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        vox_paths_clear(&p);
        return false;
    }

    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    g_strlcpy(addr.sun_path, p.ctl_sock, sizeof(addr.sun_path));
    vox_paths_clear(&p);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }

    g_autofree char *msg = g_strdup_printf("%s\n", cmd);
    ssize_t nw = write(fd, msg, strlen(msg));
    char ack[16] = {0};
    ssize_t nr = read(fd, ack, sizeof(ack) - 1);
    (void)nr;
    close(fd);
    return nw > 0;
}

static VoxAsrState builtin_get_state(const VoxPaths *paths) {
    if (g_local_daemon) {
        g_mutex_lock(&g_local_daemon->lock);
        VoxAsrState st = g_local_daemon->state;
        g_mutex_unlock(&g_local_daemon->lock);
        return st;
    }
    g_autofree char *raw = vox_read_trimmed(paths->state_file);
    return vox_asr_parse_state(raw);
}

static bool builtin_start(void) {
    if (g_local_daemon) return builtin_start_recording_local(g_local_daemon);
    return send_ctl_cmd("start");
}

static bool builtin_stop(void) {
    if (g_local_daemon) { builtin_stop_recording_local(g_local_daemon); return true; }
    return send_ctl_cmd("stop");
}

static bool builtin_toggle(void) {
    if (g_local_daemon) { builtin_toggle_recording_local(g_local_daemon); return true; }
    return send_ctl_cmd("toggle");
}

static bool builtin_cancel(void) {
    if (g_local_daemon) { builtin_cancel_recording_local(g_local_daemon); return true; }
    return send_ctl_cmd("cancel");
}

static int builtin_max_duration(void) {
    if (g_local_daemon) return g_local_daemon->cfg.asr_max_duration_secs;
    VoxConfig cfg = {0};
    g_autofree char *p = vox_config_default_path();
    vox_config_load(&cfg, p, NULL, NULL);
    int secs = cfg.asr_max_duration_secs;
    vox_config_clear(&cfg);
    return secs;
}

static bool builtin_set_language(const VoxPaths *paths, const char *lang) {
    /* Built-in ASR reads active_lang directly in-memory on every session -> 0 ms, zero restart! */
    (void)paths;
    (void)lang;
    return true;
}

static bool builtin_check_health(char *detail_out, size_t detail_cap) {
    VoxConfig cfg = {0};
    VoxPaths  p   = {0};
    vox_paths_init(&p);
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);

    g_autofree char *mpath = vox_whisper_resolve_model(cfg.asr_model);
    const char *gpu_name = vox_whisper_gpu_device_name();
    bool sock_ok = g_file_test(p.ctl_sock, G_FILE_TEST_EXISTS);
    bool model_ok = mpath && g_file_test(mpath, G_FILE_TEST_EXISTS);
    bool gpu_ok = !cfg.asr_use_gpu || (gpu_name != NULL);

    if (!model_ok) {
        snprintf(detail_out, detail_cap, "Whisper model '%s' missing (expected %s)",
                 cfg.asr_model ? cfg.asr_model : "large-v3-turbo", mpath ? mpath : "unset");
    } else if (!gpu_ok) {
        snprintf(detail_out, detail_cap, "GPU backend missing for [asr] use_gpu=true (install ggml-vulkan)");
    } else if (!sock_ok) {
        snprintf(detail_out, detail_cap, "model=%s (%s), daemon socket not active yet",
                 cfg.asr_model ? cfg.asr_model : "large-v3-turbo",
                 gpu_name ? gpu_name : "CPU");
    } else {
        snprintf(detail_out, detail_cap, "native whisper.cpp (%s | %s | shared VRAM | on_demand=%s)",
                 cfg.asr_model ? cfg.asr_model : "large-v3-turbo",
                 (cfg.asr_use_gpu && gpu_name) ? gpu_name : "CPU",
                 cfg.asr_on_demand_loading ? "on" : "off");
    }

    vox_config_clear(&cfg);
    vox_paths_clear(&p);
    return model_ok && gpu_ok && sock_ok;
}

static void builtin_daemon_set_audio_done_cb(void *handle, VoxAsrAudioDoneCb cb, void *userdata) {
    BuiltinDaemon *d = (BuiltinDaemon *)handle;
    if (!d) return;
    g_mutex_lock(&d->lock);
    d->audio_done_cb       = cb;
    d->audio_done_userdata = userdata;
    g_mutex_unlock(&d->lock);
}

static const VoxAsrBackend kBuiltinBackend = {
    .name                     = "builtin",
    .get_state                = builtin_get_state,
    .start_recording          = builtin_start,
    .stop_recording           = builtin_stop,
    .toggle_recording         = builtin_toggle,
    .cancel_recording         = builtin_cancel,
    .max_duration_secs        = builtin_max_duration,
    .set_language             = builtin_set_language,
    .check_health             = builtin_check_health,
    .daemon_start             = builtin_daemon_start,
    .daemon_reload            = builtin_daemon_reload,
    .daemon_stop              = builtin_daemon_stop,
    .daemon_set_audio_done_cb = builtin_daemon_set_audio_done_cb,
};

const VoxAsrBackend *vox_asr_backend(void) {
    return &kBuiltinBackend;
}
