/* Linux Live Meeting Engine — Dual-Track PipeWire Capture + Sample-Aligned Mixer,
 * Neural ONNX + Retroactive AHC Speaker ID, 2-Tier Priority Queue, Dynamic Brain Synthesis,
 * Capture-Veiled Vision Bookmarks, Persistent Q&A, Warm Daemon RPC & File Transcribe.
 */
#define _POSIX_C_SOURCE 200809L
#include "meeting.h"

#include "audio/audio.h"
#include "compositor/compositor.h"
#include "core/rosie_base.h"
#include "core/rosie_loopback.h"
#include "core/rosie_meeting_auto.h"
#include "core/rosie_meeting_dsp.h"
#include "core/rosie_privacy.h"
#include "core/rosie_prompt.h"
#include "core/rosie_screen.h"
#include "core/rosie_sound.h"
#include "core/rosie_speaker.h"
#include "core/rosie_synth.h"
#include "llm/llm.h"

#ifdef ROSIE_HAS_MTMD
#include "core/rosie_gemma_ctx.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define BOOKMARK_RING_SECS    28
#define BOOKMARK_RING_SAMPLES (ROSIE_MEETING_SR * BOOKMARK_RING_SECS)
#define SUBTITLE_RING_SECS    4
#define SUBTITLE_RING_SAMPLES (ROSIE_MEETING_SR * SUBTITLE_RING_SECS)
#define RT_SPSC_CAP           65536u /* ~4.096 s @ 16 kHz, power-of-2 lock-free SPSC ring */
#define RT_SPSC_MASK          (RT_SPSC_CAP - 1u)

typedef struct {
    float                buf[RT_SPSC_CAP];
    atomic_size_t        write_idx;
    atomic_size_t        read_idx;
    atomic_uint_fast64_t dropped_samples;
} MeetingRtSpsc;

typedef struct {
    GThread    *thread;
    atomic_bool done;
} AuxThreadEntry;

typedef enum {
    MJOB_CHUNK = 0,
    MJOB_BOOKMARK,
    MJOB_ASK,
    MJOB_SUBTITLE,
    MJOB_LEARN_OWNER,
    MJOB_FINISH,
} MeetingJobKind;

typedef struct {
    MeetingJobKind    kind;
    uint64_t          session_gen;
    RosieTrackId      track;
    float            *pcm;
    size_t            pcm_len;
    int64_t           offset_ms;
    int64_t           recent_ms;
    int64_t           live_now_ms;
    char             *text;       /* question or template_name */
    RosieScreenImage  screen_img; /* for MJOB_BOOKMARK */
    VoxMeetingDoneCb  done_cb;
    void             *done_userdata;
} MeetingJob;

/* Thread-safe deep-copied config snapshot (eliminates use-after-free on config reload!) */
typedef struct {
    RosieConfig cfg;
    char       *vault_dir;
    bool        diarize_on;
    RosieSubtitleMode sub_mode;
} WorkerCfgSnap;

struct VoxMeetingEngine {
    GMutex                  lock;
    GCond                   job_cond;
    VoxConfig               cfg;
    VoxPaths                paths;
    char                   *vault_dir;

    VoxMeetingBrainFn       brain_fn;
    void                   *brain_ud;
    VoxMeetingVeilFn        veil_fn;
    void                   *veil_ud;

    bool                    active;
    uint64_t                session_gen;
    bool                    paused;
    bool                    dictation_duck;
    bool                    summarizing;
    bool                    asking;
    bool                    bookmarking;
    RosieMeetingCaptureMode capture_mode;
    RosieSubtitleMode       subtitle_mode;
    int64_t                 start_mono_us;
    int64_t                 paused_accum_ms;
    int64_t                 pause_started_us;

    /* H-12: Dual-stream startup barrier + lock-free RT SPSC rings + dedicated non-RT audio ingest thread.
     * PipeWire RT callbacks touch ONLY atomics + `sys_spsc`/`mic_spsc` (zero locks, zero heap, zero disk I/O). */
    atomic_bool             streams_ready;
    atomic_bool             has_sys_stream;
    atomic_bool             paused_atomic;
    atomic_int              chunker_fast_cc;
    MeetingRtSpsc          *sys_spsc;
    MeetingRtSpsc          *mic_spsc;
    GMutex                  ingest_mu;
    GCond                   ingest_cond;
    pthread_t               ingest_thread;
    bool                    ingest_running;

    VoxAudioStream         *mic_stream;
    RosieLoopbackStream    *sys_stream;
    RosieEchoGate           echo_gate;
    RosieDualTrackMixer     mixer;
    RosieTrackChunker       mic_chunker;
    RosieTrackChunker       sys_chunker;
    RosieOpusArchive       *archive;

    /* PV-18: Chunk queue overflow telemetry & rate-limited gap markers */
    size_t                  dropped_chunks;
    int64_t                 dropped_ms_accum;
    int64_t                 last_drop_warn_us;

    /* C-12: Track & join ALL auxiliary RPC / file-transcribe worker threads on teardown */
    GMutex                  aux_mu;
    GPtrArray              *aux_threads; /* owns AuxThreadEntry* */

    /* Unified Neural ONNX + Pure-C17 Retroactive AHC Speaker Identity */
    GMutex                  spk_enc_mu;
    RosieSpeakerEncoder    *spk_enc;
    RosieSpeakerVault       spk_vault;
    char                   *spk_vault_path;
    RosieSpkSession         spk_session;
    size_t                  segs_since_recluster;
    int                     you_self_enrolled;
    char                    asr_prev_tail[160];

    /* Milestone 61: Zero-Button Autonomous Meeting Intelligence (Slide Watcher + Key Moments) */
    RosieSlideWatcher       slide_watcher;
    RosieMomentWatcher      moment_watcher;
    int64_t                 next_slide_probe_us;

    float                   you_level;
    float                   other_level;

    /* Rolling mixed audio ring for Vision Bookmarks (28 s) & Translate Subtitles (4 s) */
    float                  *bm_ring;
    size_t                  bm_ring_pos;
    bool                    bm_ring_filled;
    float                  *sub_ring;
    size_t                  sub_ring_pos;
    size_t                  sub_ring_new;
    int64_t                 last_sub_job_us;

    RosieMeetingRecord      record;

    /* Live UI feedback strings */
    char                    subtitle_text[512];
    char                    subtitle_speaker[64];
    int64_t                 subtitle_updated_us;
    char                    last_transcript[256];
    char                    last_answer[2048];
    char                    last_question[256];
    int64_t                 answer_updated_us;
    char                    flash_msg[128];
    int64_t                 flash_until_us;

    /* 2-Tier Priority Worker Queue (`hi_jobs` for Ask/Bookmark/Finish preempt `jobs` chunks!) */
    GQueue                 *hi_jobs;
    GQueue                 *jobs;
    pthread_t               worker;
    bool                    worker_running;
    atomic_bool             stop_worker;
    atomic_bool             cancel_llm;
};

static void play_sfx(const VoxConfig *cfg, RosieSfxKind kind) {
    if (!cfg || !cfg->audio_sound_effects) return;
    rosie_synth_play(kind, cfg->audio_sound_volume);
}

static void meeting_job_free(MeetingJob *j) {
    if (!j) return;
    free(j->pcm);
    free(j->text);
    rosie_screen_image_clear(&j->screen_img);
    free(j);
}

static void worker_cfg_snap_init(WorkerCfgSnap *sn, const VoxMeetingEngine *eng) {
    memset(sn, 0, sizeof(*sn));
    /* C-12 / C-10: deep-clone owned config under lock (zero shallow pointers, zero disk re-read). */
    vox_config_clone(&sn->cfg, &eng->cfg);
    sn->vault_dir  = rosie_strdup(eng->vault_dir ? eng->vault_dir : "");
    sn->diarize_on = eng->cfg.meeting_diarize;
    sn->sub_mode   = eng->subtitle_mode;
}

static void worker_cfg_snap_clear(WorkerCfgSnap *sn) {
    if (!sn) return;
    rosie_config_clear(&sn->cfg);
    free(sn->vault_dir);
    memset(sn, 0, sizeof(*sn));
}

static int64_t elapsed_ms_locked(const VoxMeetingEngine *eng) {
    if (!eng->active) return 0;
    int64_t now = g_get_monotonic_time();
    int64_t paused = eng->paused_accum_ms;
    if (eng->paused && eng->pause_started_us > 0) {
        paused += (now - eng->pause_started_us) / 1000;
    }
    int64_t el = (now - eng->start_mono_us) / 1000 - paused;
    return el < 0 ? 0 : el;
}

static void set_flash_locked(VoxMeetingEngine *eng, const char *msg, int duration_ms) {
    rosie_strlcpy(eng->flash_msg, msg ? msg : "", sizeof(eng->flash_msg));
    eng->flash_until_us = g_get_monotonic_time() + (int64_t)duration_ms * 1000;
}

static char *meeting_rpc_dir(void);

char *vox_meeting_status_path(void) {
    /* H-10 / PV-10: always place meeting_status.json inside the 0700 user-private runtime dir
     * (never a predictable world-writable /tmp/rosie_meeting_status.json fallback!). */
    char *dir = meeting_rpc_dir();
    if (!dir) return NULL;
    char *p = rosie_fs_join(dir, "meeting_status.json");
    free(dir);
    return p;
}

static bool meeting_active_window_is_hushed(void) {
    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    char reason[64] = "";
    bool hushed = rosie_privacy_is_sensitive_window(
        wctx.app_class, wctx.title, reason, sizeof(reason)
    );
    vox_compositor_clear(&wctx);
    return hushed;
}

static void write_status_json_locked(const VoxMeetingEngine *eng) {
    char *spath = vox_meeting_status_path();
    if (!spath) return;
    char *dir = rosie_fs_dirname(spath);
    if (dir) { (void)rosie_fs_mkdir_p(dir); (void)chmod(dir, 0700); free(dir); }

    /* H-10: Redact raw transcript & answer fields from status JSON on disk by default.
     * Opt-in `ROSIE_UNREDACTED_STATUS=1` still applies `rosie_privacy_redact_text()`. */
    const char *unred = getenv("ROSIE_UNREDACTED_STATUS");
    bool allow_text = (unred && strcmp(unred, "1") == 0);
    char safe_transcript[256] = "";
    char safe_answer[512]     = "";
    if (allow_text) {
        if (eng->last_transcript[0]) {
            (void)rosie_privacy_redact_text(eng->last_transcript, safe_transcript, sizeof(safe_transcript), NULL);
        }
        if (eng->last_answer[0]) {
            (void)rosie_privacy_redact_text(eng->last_answer, safe_answer, sizeof(safe_answer), NULL);
        }
    }

    RosieStr js;
    rosie_str_init(&js, 512u);
    rosie_str_append_fmt(
        &js,
        "{\"active\":%s,\"paused\":%s,\"summarizing\":%s,\"asking\":%s,\"bookmarking\":%s,"
        "\"redacted\":%s,\"id\":\"",
        eng->active ? "true" : "false",
        eng->paused ? "true" : "false",
        eng->summarizing ? "true" : "false",
        eng->asking ? "true" : "false",
        eng->bookmarking ? "true" : "false",
        allow_text ? "false" : "true"
    );
    rosie_json_append_escaped(&js, eng->record.id ? eng->record.id : "");
    rosie_str_append(&js, "\",\"capture\":\"");
    rosie_json_append_escaped(&js, rosie_meeting_capture_name(eng->capture_mode));
    rosie_str_append(&js, "\",\"speaker_backend\":\"");
    rosie_json_append_escaped(&js, rosie_spk_encoder_backend_name(eng->spk_enc));
    rosie_str_append_fmt(
        &js,
        "\",\"elapsed_ms\":%lld,\"segments\":%zu,\"notes\":%zu,\"bookmarks\":%zu,\"qas\":%zu,"
        "\"dropped_chunks\":%zu,\"last_transcript\":\"",
        (long long)elapsed_ms_locked(eng),
        eng->record.segments.len,
        eng->record.notes.len,
        eng->record.bookmarks.len,
        eng->record.qas.len,
        eng->dropped_chunks
    );
    rosie_json_append_escaped(&js, safe_transcript);
    rosie_str_append(&js, "\",\"last_answer\":\"");
    rosie_json_append_escaped(&js, safe_answer);
    rosie_str_append(&js, "\"}\n");

    (void)rosie_fs_write_atomic_mode(spath, js.data ? js.data : "", js.len, 0600u);
    rosie_str_clear(&js);
    free(spath);
}

/* Tune chunker responsiveness atomically (applied by audio ingest thread under `ingest_mu`). */
static void tune_chunkers_locked(VoxMeetingEngine *eng) {
    atomic_store_explicit(&eng->chunker_fast_cc,
                          (eng->subtitle_mode == ROSIE_SUB_ORIGINAL) ? 1 : 0,
                          memory_order_relaxed);
}

static void apply_chunker_tuning_ingest_locked(VoxMeetingEngine *eng) {
    bool fast_cc = (atomic_load_explicit(&eng->chunker_fast_cc, memory_order_relaxed) != 0);
    eng->sys_chunker.min_chunk_ms   = fast_cc ? 1300 : 2400;
    eng->sys_chunker.pause_flush_ms = fast_cc ? 550  : 900;
    eng->sys_chunker.max_chunk_ms   = fast_cc ? 8000 : 22000;
    eng->mic_chunker.min_chunk_ms   = fast_cc ? 1300 : 2400;
    eng->mic_chunker.pause_flush_ms = fast_cc ? 550  : 900;
    eng->mic_chunker.max_chunk_ms   = fast_cc ? 8000 : 22000;
}

static void enqueue_job_locked(VoxMeetingEngine *eng, MeetingJob *j, bool high_prio) {
    GQueue *q = high_prio ? eng->hi_jobs : eng->jobs;
    if (!q) {
        meeting_job_free(j);
        return;
    }
    if (!high_prio && j->kind == MJOB_SUBTITLE && g_queue_get_length(q) > 2) {
        meeting_job_free(j);
        return;
    }
    if (!high_prio && j->kind == MJOB_CHUNK && g_queue_get_length(q) > 16) {
        /* PV-18: Surface queue saturation instead of silently dropping speech chunks! */
        int64_t drop_ms = (int64_t)((j->pcm_len * 1000u) / ROSIE_MEETING_SR);
        if (drop_ms < 500) drop_ms = 500;
        eng->dropped_chunks++;
        eng->dropped_ms_accum += drop_ms;

        int64_t now_us = g_get_monotonic_time();
        if (now_us - eng->last_drop_warn_us >= 5000000LL) {
            eng->last_drop_warn_us = now_us;
            int dropped_s = (int)((eng->dropped_ms_accum + 500) / 1000);
            if (dropped_s < 1) dropped_s = 1;
            fprintf(stderr,
                    "rosie-meeting: ASR chunk queue saturated (>16) — dropped %zu chunk(s) (~%ds audio)\n",
                    eng->dropped_chunks, dropped_s);
            set_flash_locked(eng, "⚠ ASR backlog — speech chunk dropped", 3500);
            if (eng->active && eng->record.id && eng->vault_dir) {
                char gap[96];
                snprintf(gap, sizeof(gap), "[audio gap — %d s dropped]", dropped_s);
                (void)rosie_meeting_append_segment(eng->vault_dir, &eng->record,
                                                   j->offset_ms, eng->dropped_ms_accum,
                                                   "System", gap);
                eng->dropped_ms_accum = 0;
            }
            write_status_json_locked(eng);
        }
        meeting_job_free(j);
        return;
    }
    if (j->session_gen == 0u) j->session_gen = eng->session_gen;
    g_queue_push_tail(q, j);
    g_cond_signal(&eng->job_cond);
}

static void push_ring(float *ring, size_t cap, size_t *pos, bool *filled, const float *pcm, size_t n) {
    if (!ring || !pcm || n == 0u) return;
    for (size_t i = 0u; i < n; i++) {
        ring[*pos] = pcm[i];
        (*pos)++;
        if (*pos >= cap) {
            *pos = 0u;
            if (filled) *filled = true;
        }
    }
}

static float *snapshot_ring(const float *ring, size_t cap, size_t pos, bool filled, size_t *out_len) {
    size_t count = filled ? cap : pos;
    if (!ring || count == 0u) {
        if (out_len) *out_len = 0u;
        return NULL;
    }
    float *out = (float *)malloc(count * sizeof(float));
    if (!out) {
        if (out_len) *out_len = 0u;
        return NULL;
    }
    if (!filled) {
        memcpy(out, ring, count * sizeof(float));
    } else {
        size_t tail = cap - pos;
        memcpy(out, ring + pos, tail * sizeof(float));
        memcpy(out + tail, ring, pos * sizeof(float));
    }
    if (out_len) *out_len = count;
    return out;
}

static float rms_to_visual(float rms) {
    if (rms <= 1e-5f) return 0.0f;
    float db = 20.0f * log10f(rms);
    float norm = (db + 52.0f) / 40.0f;
    return ROSIE_CLAMP(norm, 0.0f, 1.0f);
}

static void rt_spsc_reset(MeetingRtSpsc *r) {
    if (!r) return;
    atomic_store_explicit(&r->write_idx, 0u, memory_order_relaxed);
    atomic_store_explicit(&r->read_idx, 0u, memory_order_relaxed);
    atomic_store_explicit(&r->dropped_samples, 0u, memory_order_relaxed);
}

/* Lock-free, wait-free SPSC producer (called on PipeWire RT thread: ZERO locks, ZERO alloc, ZERO I/O). */
static void rt_spsc_push(MeetingRtSpsc *r, const float *pcm, size_t n) {
    if (!r || !pcm || n == 0u) return;
    size_t w  = atomic_load_explicit(&r->write_idx, memory_order_relaxed);
    size_t rd = atomic_load_explicit(&r->read_idx, memory_order_acquire);
    size_t used  = w - rd;
    size_t avail = (used < RT_SPSC_CAP) ? (RT_SPSC_CAP - used) : 0u;
    size_t take  = (n < avail) ? n : avail;
    if (take > 0u) {
        size_t pos   = w & RT_SPSC_MASK;
        size_t first = RT_SPSC_CAP - pos;
        if (first > take) first = take;
        memcpy(r->buf + pos, pcm, first * sizeof(float));
        if (take > first) {
            memcpy(r->buf, pcm + first, (take - first) * sizeof(float));
        }
        atomic_store_explicit(&r->write_idx, w + take, memory_order_release);
    }
    if (take < n) {
        atomic_fetch_add_explicit(&r->dropped_samples, (uint64_t)(n - take), memory_order_relaxed);
    }
}

/* Lock-free SPSC consumer (called exclusively by non-RT audio ingest thread). */
static size_t rt_spsc_pop(MeetingRtSpsc *r, float *dst, size_t max_n) {
    if (!r || !dst || max_n == 0u) return 0u;
    size_t rd = atomic_load_explicit(&r->read_idx, memory_order_relaxed);
    size_t w  = atomic_load_explicit(&r->write_idx, memory_order_acquire);
    size_t avail = w - rd;
    size_t take  = (avail < max_n) ? avail : max_n;
    if (take > 0u) {
        size_t pos   = rd & RT_SPSC_MASK;
        size_t first = RT_SPSC_CAP - pos;
        if (first > take) first = take;
        memcpy(dst, r->buf + pos, first * sizeof(float));
        if (take > first) {
            memcpy(dst + first, r->buf, (take - first) * sizeof(float));
        }
        atomic_store_explicit(&r->read_idx, rd + take, memory_order_release);
    }
    return take;
}

static size_t rt_spsc_avail(const MeetingRtSpsc *r) {
    if (!r) return 0u;
    size_t w  = atomic_load_explicit(&r->write_idx, memory_order_acquire);
    size_t rd = atomic_load_explicit(&r->read_idx, memory_order_acquire);
    return w - rd;
}

/* Flush chunkers under `ingest_mu` (caller MUST NOT hold `eng->lock`) and enqueue emitted chunks. */
static void flush_chunkers_to_queue_unlocked(VoxMeetingEngine *eng) {
    float *sys_pcm = NULL, *mic_pcm = NULL;
    size_t sys_len = 0u, mic_len = 0u;
    int64_t sys_ms = 0, mic_ms = 0;

    g_mutex_lock(&eng->ingest_mu);
    bool got_sys = rosie_track_chunker_flush(&eng->sys_chunker, &sys_pcm, &sys_len, &sys_ms);
    bool got_mic = rosie_track_chunker_flush(&eng->mic_chunker, &mic_pcm, &mic_len, &mic_ms);
    g_mutex_unlock(&eng->ingest_mu);

    if (!got_sys && !got_mic) return;
    g_mutex_lock(&eng->lock);
    if (got_sys) {
        MeetingJob *cj = (MeetingJob *)calloc(1u, sizeof(MeetingJob));
        if (cj) {
            cj->kind = MJOB_CHUNK; cj->track = ROSIE_TRACK_OTHER;
            cj->pcm = sys_pcm; cj->pcm_len = sys_len; cj->offset_ms = sys_ms;
            enqueue_job_locked(eng, cj, false);
        } else free(sys_pcm);
    }
    if (got_mic) {
        MeetingJob *cj = (MeetingJob *)calloc(1u, sizeof(MeetingJob));
        if (cj) {
            cj->kind = MJOB_CHUNK; cj->track = ROSIE_TRACK_YOU;
            cj->pcm = mic_pcm; cj->pcm_len = mic_len; cj->offset_ms = mic_ms;
            enqueue_job_locked(eng, cj, false);
        } else free(mic_pcm);
    }
    g_mutex_unlock(&eng->lock);
}

/* =========================================================================
 * Real-Time Audio Capture Callbacks (PipeWire RT threads — 100% Lock-Free!)
 * ========================================================================= */

static void on_sys_samples(const float *pcm, size_t n, void *userdata) {
    VoxMeetingEngine *eng = (VoxMeetingEngine *)userdata;
    if (!eng || !pcm || n == 0u) return;
    /* H-12: Drop pre-ready frames until BOTH streams are assigned (`streams_ready`). */
    if (!atomic_load_explicit(&eng->streams_ready, memory_order_acquire)) return;
    if (atomic_load_explicit(&eng->paused_atomic, memory_order_relaxed)) return;
    rt_spsc_push(eng->sys_spsc, pcm, n);
}

static void on_mic_samples(const float *pcm, size_t n, void *userdata) {
    VoxMeetingEngine *eng = (VoxMeetingEngine *)userdata;
    if (!eng || !pcm || n == 0u) return;
    if (!atomic_load_explicit(&eng->streams_ready, memory_order_acquire)) return;
    if (atomic_load_explicit(&eng->paused_atomic, memory_order_relaxed)) return;
    rt_spsc_push(eng->mic_spsc, pcm, n);
}

/* Process one drained audio step (mic + sys) cleanly on the non-RT audio ingest thread.
 * Runs echo gate, dual-track mixer, synchronous Opus disk archive writes, and VAD chunkers
 * under `ingest_mu` WITHOUT holding `eng->lock` (never blocks PipeWire RT or 144 Hz HUD!). */
static void ingest_drain_step(VoxMeetingEngine *eng, bool force_drain) {
    g_mutex_lock(&eng->lock);
    bool active = eng->active;
    bool paused = eng->paused;
    bool duck   = eng->dictation_duck;
    RosieMeetingCaptureMode cap_mode = eng->capture_mode;
    RosieSubtitleMode sub_mode = eng->subtitle_mode;
    int64_t now_ms = elapsed_ms_locked(eng);
    g_mutex_unlock(&eng->lock);

    bool has_sys = atomic_load_explicit(&eng->has_sys_stream, memory_order_acquire);
    float mic_blk[1600];
    float sys_blk[1600];
    float mixed_blk[1600];
    float *mic_chunk = NULL, *sys_chunk = NULL;
    size_t mic_clen = 0u, sys_clen = 0u;
    int64_t mic_cms = 0, sys_cms = 0;
    bool got_mic_chunk = false, got_sys_chunk = false;
    bool have_mixed = false;
    bool have_mic_direct_bm = false;
    float mic_vis = -1.0f, sys_vis = -1.0f;
    float sys_env = 0.0f;

    /* Serialize SPSC pops + DSP + .vma archive writes under `ingest_mu` (never nests with `eng->lock`). */
    g_mutex_lock(&eng->ingest_mu);
    size_t n_mic = rt_spsc_pop(eng->mic_spsc, mic_blk, ROSIE_ARRAY_LEN(mic_blk));
    size_t n_sys = rt_spsc_pop(eng->sys_spsc, sys_blk, ROSIE_ARRAY_LEN(sys_blk));
    if (n_mic == 0u && n_sys == 0u) {
        g_mutex_unlock(&eng->ingest_mu);
        return;
    }
    if (!force_drain && (!active || paused)) {
        g_mutex_unlock(&eng->ingest_mu);
        g_mutex_lock(&eng->lock);
        eng->you_level *= 0.85f;
        eng->other_level *= 0.85f;
        g_mutex_unlock(&eng->lock);
        return;
    }

    apply_chunker_tuning_ingest_locked(eng);

    if (n_mic > 0u && cap_mode == ROSIE_MEETING_DUAL) {
        float mic_env = 0.0f;
        bool bleed = duck || rosie_echo_gate_is_bleed(&eng->echo_gate, mic_blk, n_mic, &mic_env);
        mic_vis = bleed ? -2.0f : rms_to_visual(mic_env);
        if (!bleed) {
            if (has_sys) {
                rosie_dual_mixer_push_mic(&eng->mixer, mic_blk, n_mic);
            } else {
                if (eng->archive) (void)rosie_opus_archive_write(eng->archive, mic_blk, n_mic);
                have_mic_direct_bm = true;
            }
        }
        got_mic_chunk = rosie_track_chunker_feed(&eng->mic_chunker, mic_blk, n_mic, now_ms, bleed,
                                                 &mic_chunk, &mic_clen, &mic_cms);
    }

    if (n_sys > 0u) {
        sys_env = rosie_echo_gate_feed_sys(&eng->echo_gate, sys_blk, n_sys);
        sys_vis = rms_to_visual(sys_env);
        rosie_dual_mixer_mix_sys(&eng->mixer, sys_blk, n_sys, mixed_blk);
        if (eng->archive) (void)rosie_opus_archive_write(eng->archive, mixed_blk, n_sys);
        have_mixed = true;
        got_sys_chunk = rosie_track_chunker_feed(&eng->sys_chunker, sys_blk, n_sys, now_ms, false,
                                                 &sys_chunk, &sys_clen, &sys_cms);
    }
    g_mutex_unlock(&eng->ingest_mu);

    g_mutex_lock(&eng->lock);
    if (mic_vis == -2.0f) {
        eng->you_level *= 0.80f;
    } else if (mic_vis >= 0.0f) {
        eng->you_level = eng->you_level * 0.65f + mic_vis * 0.35f;
    }
    if (sys_vis >= 0.0f) {
        eng->other_level = eng->other_level * 0.65f + sys_vis * 0.35f;
    }
    if (have_mic_direct_bm) {
        push_ring(eng->bm_ring, BOOKMARK_RING_SAMPLES, &eng->bm_ring_pos, &eng->bm_ring_filled, mic_blk, n_mic);
    }
    if (have_mixed) {
        push_ring(eng->bm_ring, BOOKMARK_RING_SAMPLES, &eng->bm_ring_pos, &eng->bm_ring_filled, mixed_blk, n_sys);
    }
    if (n_sys > 0u && sub_mode == ROSIE_SUB_TRANSLATE && !force_drain) {
        push_ring(eng->sub_ring, SUBTITLE_RING_SAMPLES, &eng->sub_ring_pos, NULL, sys_blk, n_sys);
        eng->sub_ring_new += n_sys;
        int64_t now_us = g_get_monotonic_time();
        if (eng->sub_ring_new >= (size_t)(ROSIE_MEETING_SR * 24 / 10) &&
            now_us - eng->last_sub_job_us >= 2100000 &&
            sys_env >= 0.012f) {
            size_t snap_n = 0u;
            float *snap = snapshot_ring(eng->sub_ring, SUBTITLE_RING_SAMPLES,
                                        eng->sub_ring_pos,
                                        eng->sub_ring_new >= SUBTITLE_RING_SAMPLES, &snap_n);
            eng->sub_ring_new = 0u;
            eng->last_sub_job_us = now_us;
            if (snap && snap_n >= 8000u) {
                MeetingJob *sj = (MeetingJob *)calloc(1u, sizeof(MeetingJob));
                if (sj) {
                    sj->kind      = MJOB_SUBTITLE;
                    sj->track     = ROSIE_TRACK_OTHER;
                    sj->pcm       = snap;
                    sj->pcm_len   = snap_n;
                    sj->offset_ms = now_ms;
                    enqueue_job_locked(eng, sj, false);
                } else free(snap);
            } else free(snap);
        }
    }
    if (got_mic_chunk) {
        MeetingJob *j = (MeetingJob *)calloc(1u, sizeof(MeetingJob));
        if (j) {
            j->kind      = MJOB_CHUNK;
            j->track     = ROSIE_TRACK_YOU;
            j->pcm       = mic_chunk;
            j->pcm_len   = mic_clen;
            j->offset_ms = mic_cms;
            enqueue_job_locked(eng, j, false);
        } else free(mic_chunk);
    }
    if (got_sys_chunk) {
        MeetingJob *j = (MeetingJob *)calloc(1u, sizeof(MeetingJob));
        if (j) {
            j->kind      = MJOB_CHUNK;
            j->track     = ROSIE_TRACK_OTHER;
            j->pcm       = sys_chunk;
            j->pcm_len   = sys_clen;
            j->offset_ms = sys_cms;
            enqueue_job_locked(eng, j, false);
        } else free(sys_chunk);
    }
    g_mutex_unlock(&eng->lock);
}

static void *meeting_ingest_thread_main(void *arg) {
    VoxMeetingEngine *eng = (VoxMeetingEngine *)arg;
    while (!atomic_load(&eng->stop_worker)) {
        if (rt_spsc_avail(eng->sys_spsc) > 0u || rt_spsc_avail(eng->mic_spsc) > 0u) {
            ingest_drain_step(eng, false);
            continue;
        }
        g_mutex_lock(&eng->ingest_mu);
        if (!atomic_load(&eng->stop_worker)) {
            if (atomic_load_explicit(&eng->streams_ready, memory_order_acquire)) {
                gint64 until = g_get_monotonic_time() + 10000LL; /* 10 ms active cadence */
                (void)g_cond_wait_until(&eng->ingest_cond, &eng->ingest_mu, until);
            } else {
                /* 0.0% idle CPU when no meeting is recording */
                g_cond_wait(&eng->ingest_cond, &eng->ingest_mu);
            }
        }
        g_mutex_unlock(&eng->ingest_mu);
    }
    return NULL;
}

/* =========================================================================
 * Local Multimodal & Dynamic Brain Inference Helpers
 * ========================================================================= */

static RosieSpeakerEncoder *meeting_ensure_spk_enc(VoxMeetingEngine *eng) {
    if (!eng) return NULL;
    g_mutex_lock(&eng->spk_enc_mu);
    if (!eng->spk_enc) {
        eng->spk_enc = rosie_spk_encoder_new(NULL);
    }
    RosieSpeakerEncoder *enc = eng->spk_enc;
    g_mutex_unlock(&eng->spk_enc_mu);
    return enc;
}

static char *infer_audio_chunk(
    const VoxConfig   *cfg,
    const char        *sys_prompt,
    const char        *prev_tail_opt,
    const float       *pcm,
    size_t             n,
    const atomic_bool *cancel,
    int                max_tokens
) {
#ifdef ROSIE_HAS_MTMD
    if (!pcm || n < 3200u) return NULL;
    char user_p[320];
    if (prev_tail_opt && prev_tail_opt[0]) {
        snprintf(user_p, sizeof(user_p),
                 "Previous context (for spelling continuity only, do not repeat): \"%.140s\"\n"
                 "Transcribe ONLY the new speech in this audio clip accurately.",
                 prev_tail_opt);
    } else {
        rosie_strlcpy(user_p, "Transcribe the speech accurately.", sizeof(user_p));
    }
    char *raw = rosie_gemma_generate_audio(
        cfg, sys_prompt, user_p,
        pcm, n, 0.0f, max_tokens, cancel, false, NULL, NULL, NULL, NULL
    );
    if (!raw) return NULL;
    char *clean = rosie_llm_sanitize_output(raw);
    free(raw);
    if (!clean || !*clean) { free(clean); return NULL; }
    return clean;
#else
    (void)cfg; (void)sys_prompt; (void)prev_tail_opt; (void)pcm; (void)n; (void)cancel; (void)max_tokens;
    return NULL;
#endif
}

static char *infer_audio_vision_bookmark(
    const VoxConfig        *cfg,
    const char             *sys_prompt,
    const float            *pcm,
    size_t                  n,
    const RosieScreenImage *img,
    const atomic_bool      *cancel
) {
#ifdef ROSIE_HAS_MTMD
    char *raw = rosie_gemma_generate_audio_vision(
        cfg, sys_prompt, "Capture the key points shown on this screen/slide and spoken in the audio.",
        (pcm && n >= 3200u) ? pcm : NULL, (pcm && n >= 3200u) ? n : 0u,
        (img && img->rgb) ? img : NULL,
        0.1f, 220, cancel, false, NULL, NULL, NULL, NULL
    );
    if (!raw) return NULL;
    char *clean = rosie_llm_sanitize_output(raw);
    free(raw);
    return clean;
#else
    (void)cfg; (void)sys_prompt; (void)pcm; (void)n; (void)img; (void)cancel;
    return NULL;
#endif
}

/* Prefer Rosie's dynamic Brain (`Qwen3.5-9B`) for meeting synthesis & Q&A when wired;
 * seamlessly falls back to local Gemma 4 E4B when standalone or Brain unavailable! */
static char *infer_text_smart(
    VoxMeetingEngine *eng_opt,
    const VoxConfig  *cfg,
    const char       *sys_prompt,
    const char       *user_content,
    int               max_tokens
) {
    VoxMeetingBrainFn bfn = NULL;
    void             *bud = NULL;
    if (eng_opt) {
        g_mutex_lock(&eng_opt->lock);
        bfn = eng_opt->brain_fn;
        bud = eng_opt->brain_ud;
        g_mutex_unlock(&eng_opt->lock);
    }
    if (bfn) {
        size_t cap = (max_tokens > 400) ? 8192u : 3072u;
        char *buf = (char *)calloc(1u, cap);
        if (buf) {
            if (bfn(sys_prompt, user_content, max_tokens, buf, cap, bud) && buf[0]) {
                char *clean = rosie_llm_sanitize_output(buf);
                free(buf);
                if (clean && *clean) return clean;
                free(clean);
            } else {
                free(buf);
            }
        }
    }
#ifdef ROSIE_HAS_MTMD
    char *raw = rosie_gemma_generate_text(cfg, sys_prompt, user_content, 0.15f, max_tokens, NULL, NULL);
    if (!raw) return NULL;
    char *clean = rosie_llm_sanitize_output(raw);
    free(raw);
    return clean;
#else
    (void)cfg; (void)sys_prompt; (void)user_content; (void)max_tokens;
    return NULL;
#endif
}

static bool save_rgb_png(const RosieScreenImage *img, const char *path) {
    if (!img || !img->rgb || img->width <= 0 || img->height <= 0 || !path) return false;
    char *dir = rosie_fs_dirname(path);
    if (dir) { rosie_fs_mkdir_p(dir); (void)chmod(dir, 0700); free(dir); }
    GdkPixbuf *pb = gdk_pixbuf_new_from_data(
        img->rgb, GDK_COLORSPACE_RGB, FALSE, 8,
        img->width, img->height, img->width * 3, NULL, NULL
    );
    if (!pb) return false;
    GError *err = NULL;
    gboolean ok = gdk_pixbuf_save(pb, path, "png", &err, NULL);
    if (err) g_error_free(err);
    g_object_unref(pb);
    if (ok == TRUE) (void)chmod(path, 0600);
    return ok == TRUE;
}

typedef struct {
    VoxMeetingDoneCb cb;
    void            *userdata;
    char            *id;
    char            *title;
    char            *md_path;
} FinishDispatch;

static gboolean finish_dispatch_main(gpointer data) {
    FinishDispatch *d = (FinishDispatch *)data;
    if (d->cb) d->cb(d->id, d->title, d->md_path, d->userdata);
    free(d->id);
    free(d->title);
    free(d->md_path);
    free(d);
    return G_SOURCE_REMOVE;
}

/* Sync any retroactively re-clustered speaker labels back into `record` + JSONL + Markdown */
static size_t apply_recluster_locked(VoxMeetingEngine *eng, const char *vault_dir) {
    size_t changed = rosie_spk_session_recluster(&eng->spk_session, &eng->spk_vault);
    if (changed == 0u || !eng->record.id) return 0u;
    size_t synced = 0u;
    for (size_t i = 0u; i < eng->spk_session.count; i++) {
        const RosieSpkObs *o = &eng->spk_session.obs[i];
        if (o->is_you || o->seg_idx >= eng->record.segments.len) continue;
        if (rosie_meeting_relabel_segment(vault_dir, &eng->record, o->seg_idx, o->label)) {
            synced++;
        }
    }
    if (synced > 0u) {
        (void)rosie_meeting_export_markdown(vault_dir, &eng->record);
        fprintf(stderr, "rosie-meeting: retroactive AHC re-clustered %zu segment label(s)\n", synced);
    }
    return synced;
}

static void trigger_bookmark_internal(VoxMeetingEngine *eng, bool is_auto);

/* =========================================================================
 * 2-Tier Priority Background Inference Worker Thread
 * ========================================================================= */

static void *meeting_worker_main(void *arg) {
    VoxMeetingEngine *eng = (VoxMeetingEngine *)arg;

    while (!atomic_load(&eng->stop_worker)) {
        bool run_slide_probe = false;
        int64_t probe_elapsed_ms = 0;

        g_mutex_lock(&eng->lock);
        while (!atomic_load(&eng->stop_worker) &&
               g_queue_is_empty(eng->hi_jobs) && g_queue_is_empty(eng->jobs)) {
            if (eng->active && !eng->paused && !eng->bookmarking && !eng->summarizing) {
                int64_t now_us = g_get_monotonic_time();
                if (eng->next_slide_probe_us <= 0) eng->next_slide_probe_us = now_us + 4000000LL;
                if (now_us >= eng->next_slide_probe_us) {
                    eng->next_slide_probe_us = now_us + 4000000LL;
                    run_slide_probe = true;
                    probe_elapsed_ms = elapsed_ms_locked(eng);
                    break;
                }
                g_cond_wait_until(&eng->job_cond, &eng->lock, eng->next_slide_probe_us);
            } else {
                g_cond_wait(&eng->job_cond, &eng->lock);
            }
        }
        /* Always drain high-priority interactive jobs (Ask/Bookmark/Finish) BEFORE chunk backlog! */
        MeetingJob *job = !g_queue_is_empty(eng->hi_jobs)
                        ? (MeetingJob *)g_queue_pop_head(eng->hi_jobs)
                        : (MeetingJob *)g_queue_pop_head(eng->jobs);
        uint64_t cur_gen = eng->session_gen;
        WorkerCfgSnap snap;
        memset(&snap, 0, sizeof(snap));
        char prev_tail[160] = "";
        bool stale_job = false;
        if (job) {
            if (job->kind != MJOB_LEARN_OWNER && job->session_gen != cur_gen) {
                stale_job = true;
            } else {
                worker_cfg_snap_init(&snap, eng);
                rosie_strlcpy(prev_tail, eng->asr_prev_tail, sizeof(prev_tail));
            }
            run_slide_probe = false;
        }
        g_mutex_unlock(&eng->lock);
        if (stale_job) {
            meeting_job_free(job);
            continue;
        }

        /* Autonomous zero-button slide-change probe (4s cadence, 0% CPU when idle, zero flicker!) */
        if (run_slide_probe) {
            VoxWindowContext wctx = {0};
            vox_compositor_query_active(&wctx);
            char hush_reason[64] = "";
            bool hushed = rosie_privacy_is_sensitive_window(
                wctx.app_class, wctx.title, hush_reason, sizeof(hush_reason)
            );
            vox_compositor_clear(&wctx);
            if (hushed) {
                continue;
            }
            const RosieScreenBackend *scr = rosie_screen_backend();
            if (scr && scr->capture_active_window) {
                RosieScreenImage thumb = {0};
                if (scr->capture_active_window(320, &thumb) && thumb.rgb &&
                    thumb.width >= 32 && thumb.height >= 32) {
                    g_mutex_lock(&eng->lock);
                    bool fire = eng->active && !eng->paused && !eng->bookmarking &&
                                rosie_slide_watcher_feed(&eng->slide_watcher, thumb.rgb,
                                                         thumb.width, thumb.height, 3, probe_elapsed_ms);
                    g_mutex_unlock(&eng->lock);
                    rosie_screen_image_clear(&thumb);
                    if (fire) {
                        fprintf(stderr, "rosie-meeting: auto-detected settled slide change at %lldms\n",
                                (long long)probe_elapsed_ms);
                        trigger_bookmark_internal(eng, true);
                    }
                } else {
                    rosie_screen_image_clear(&thumb);
                }
            }
            continue;
        }

        if (!job) continue;

        if (job->kind == MJOB_CHUNK && job->pcm && job->pcm_len > 0u) {
            /* Sub-segment turn-change diarization: split rapid back-to-back speaker turns BEFORE ASR! */
            RosieSpkSpan spans[ROSIE_SPK_MAX_SPLITS];
            size_t n_spans = 1u;
            spans[0].start_sample = 0u;
            spans[0].end_sample   = job->pcm_len;
            if (job->track != ROSIE_TRACK_YOU && snap.diarize_on && job->pcm_len >= 70400u) {
                n_spans = rosie_spk_detect_turn_splits(eng->spk_enc, job->pcm, job->pcm_len,
                                                       spans, ROSIE_SPK_MAX_SPLITS);
                if (n_spans > 1u) {
                    fprintf(stderr, "rosie-meeting: split %.1fs chunk into %zu sub-turns at speaker change\n",
                            (double)job->pcm_len / (double)ROSIE_MEETING_SR, n_spans);
                }
            }

            char *sys_p = rosie_llm_build_audio_dictation_prompt(&snap.cfg, "auto", "prose");
            for (size_t sp = 0u; sp < n_spans && !atomic_load(&eng->cancel_llm); sp++) {
                const float *sub_pcm = job->pcm + spans[sp].start_sample;
                size_t       sub_len = spans[sp].end_sample - spans[sp].start_sample;
                if (sub_len < 4800u) continue;
                int64_t sub_ms = job->offset_ms + (int64_t)((spans[sp].start_sample * 1000u) / ROSIE_MEETING_SR);

                /* Extract neural ONNX (or 32-dim FFT fallback) embedding outside the lock! */
                float emb[ROSIE_SPK_MAX_DIM];
                uint32_t emb_dim = 0u;
                float quality = 0.5f;
                bool overlap = false;
                bool has_emb = false;
                if (snap.diarize_on &&
                    (job->track != ROSIE_TRACK_YOU || sub_len >= 32000u)) {
                    has_emb = rosie_spk_encoder_extract(eng->spk_enc, sub_pcm, sub_len,
                                                        emb, &emb_dim, &quality, &overlap);
                }

                char *txt = infer_audio_chunk(&snap.cfg, sys_p, prev_tail, sub_pcm, sub_len,
                                              &eng->cancel_llm, 256);
                if (txt && *txt) {
                    int64_t dur_ms = (int64_t)((sub_len * 1000u) / ROSIE_MEETING_SR);
                    float dur_s = (float)dur_ms / 1000.0f;
                    /* Query Auto-Hush OUTSIDE `eng->lock` so compositor IPC never stalls the HUD! */
                    bool chunk_hushed = (job->track == ROSIE_TRACK_YOU && has_emb && !overlap &&
                                         quality >= 0.60f && sub_len >= 32000u)
                                      ? meeting_active_window_is_hushed()
                                      : false;

                    g_mutex_lock(&eng->lock);
                    if (eng->record.id && job->session_gen == eng->session_gen) {
                        char speaker[64] = "Other";
                        size_t seg_idx = eng->record.segments.len;
                        if (job->track == ROSIE_TRACK_YOU) {
                            rosie_spk_session_add_obs(&eng->spk_session, seg_idx,
                                                      has_emb ? emb : NULL, has_emb ? emb_dim : 0u,
                                                      dur_s, has_emb ? quality : 1.0f,
                                                      true, overlap, &eng->spk_vault,
                                                      speaker, sizeof(speaker), NULL);
                            /* C-07: Passive adaptation of "You" ONLY when an explicit owner anchor ALREADY exists
                             * AND Auto-Hush is NOT active! Never silently auto-create/lock slot 0 from passive audio. */
                            if (has_emb && !overlap && !chunk_hushed && quality >= 0.60f && sub_len >= 32000u &&
                                eng->you_self_enrolled < ROSIE_SPK_MAX_PROTOS) {
                                const char *be = rosie_spk_encoder_backend_name(eng->spk_enc);
                                const RosieSpeakerProfile *you_pr = rosie_spk_vault_find_owner(&eng->spk_vault, be);
                                if (you_pr && you_pr->n_protos > 0u) {
                                    char owner_nm[64];
                                    rosie_strlcpy(owner_nm, you_pr->name, sizeof(owner_nm));
                                    if (rosie_spk_vault_adapt(&eng->spk_vault, owner_nm, be,
                                                              emb, emb_dim, false)) {
                                        eng->you_self_enrolled++;
                                        if (eng->spk_vault_path) {
                                            (void)rosie_spk_vault_save(&eng->spk_vault, eng->spk_vault_path);
                                        }
                                    }
                                }
                            }
                        } else if (snap.diarize_on) {
                            rosie_spk_session_add_obs(&eng->spk_session, seg_idx,
                                                      has_emb ? emb : NULL, has_emb ? emb_dim : 0u,
                                                      dur_s, quality, false, overlap,
                                                      &eng->spk_vault, speaker, sizeof(speaker), NULL);
                        }

                        rosie_meeting_append_segment(snap.vault_dir, &eng->record,
                                                     sub_ms, dur_ms, speaker, txt);

                        /* Save rolling tail (~120 chars) for next chunk/sub-turn spelling continuity */
                        size_t tlen = strlen(txt);
                        const char *tail_src = (tlen > 120u) ? (txt + (tlen - 120u)) : txt;
                        rosie_strlcpy(eng->asr_prev_tail, tail_src, sizeof(eng->asr_prev_tail));
                        rosie_strlcpy(prev_tail, tail_src, sizeof(prev_tail));
                        snprintf(eng->last_transcript, sizeof(eng->last_transcript),
                                 "%s: %.190s", speaker, txt);

                        if (eng->subtitle_mode == ROSIE_SUB_ORIGINAL) {
                            rosie_strlcpy(eng->subtitle_text, txt, sizeof(eng->subtitle_text));
                            rosie_strlcpy(eng->subtitle_speaker, speaker, sizeof(eng->subtitle_speaker));
                            eng->subtitle_updated_us = g_get_monotonic_time();
                        }

                        /* Autonomous Key-Moment Auto-Highlighter: logs high-signal decisions/deadlines/blockers! */
                        char moment_lbl[256] = "";
                        RosieMomentKind mk = rosie_moment_watcher_eval(&eng->moment_watcher, sub_ms,
                                                                       speaker, txt, moment_lbl, sizeof(moment_lbl));
                        if (mk != ROSIE_MOMENT_NONE && moment_lbl[0]) {
                            (void)rosie_meeting_append_note(snap.vault_dir, &eng->record, sub_ms, moment_lbl);
                            if (g_get_monotonic_time() > eng->flash_until_us) {
                                char badge[64];
                                snprintf(badge, sizeof(badge), "★ %s noted", rosie_moment_kind_name(mk));
                                set_flash_locked(eng, badge, 2200);
                            }
                        }

                        /* Periodic retroactive global AHC re-clustering every 6 remote segments */
                        eng->segs_since_recluster++;
                        if (snap.diarize_on && eng->segs_since_recluster >= 6u) {
                            eng->segs_since_recluster = 0u;
                            (void)apply_recluster_locked(eng, snap.vault_dir);
                        }
                        write_status_json_locked(eng);
                    }
                    g_mutex_unlock(&eng->lock);
                }
                free(txt);
            }
            free(sys_p);
        } else if (job->kind == MJOB_SUBTITLE && job->pcm && job->pcm_len > 0u &&
                   snap.sub_mode == ROSIE_SUB_TRANSLATE) {
            const char *tgt = rosie_config_resolve_translate_target(&snap.cfg, snap.cfg.primary_language);
            char *sys_p = rosie_meeting_build_subtitle_system(&snap.cfg, true, tgt);
            char *txt = infer_audio_chunk(&snap.cfg, sys_p, NULL, job->pcm, job->pcm_len,
                                          &eng->cancel_llm, 96);
            free(sys_p);
            if (txt && *txt) {
                g_mutex_lock(&eng->lock);
                if (job->session_gen == eng->session_gen) {
                    rosie_strlcpy(eng->subtitle_text, txt, sizeof(eng->subtitle_text));
                    rosie_strlcpy(eng->subtitle_speaker, tgt ? tgt : "CC", sizeof(eng->subtitle_speaker));
                    eng->subtitle_updated_us = g_get_monotonic_time();
                }
                g_mutex_unlock(&eng->lock);
            }
            free(txt);
        } else if (job->kind == MJOB_BOOKMARK) {
            char *img_rel = NULL;
            g_mutex_lock(&eng->lock);
            bool gen_ok = (job->session_gen == eng->session_gen);
            char *mid = (gen_ok && eng->record.id) ? rosie_strdup(eng->record.id) : NULL;
            g_mutex_unlock(&eng->lock);

            if (mid && job->screen_img.rgb) {
                img_rel = rosie_asprintf("assets/%s_%lld.png", mid, (long long)job->offset_ms);
                char *abs_png = rosie_fs_join(snap.vault_dir, img_rel);
                if (!save_rgb_png(&job->screen_img, abs_png)) {
                    free(img_rel);
                    img_rel = NULL;
                }
                free(abs_png);
            }

            char *cap = NULL;
            if (mid) {
                char *sys_p = rosie_meeting_build_bookmark_system(&snap.cfg);
                cap = infer_audio_vision_bookmark(&snap.cfg, sys_p, job->pcm, job->pcm_len,
                                                  &job->screen_img, &eng->cancel_llm);
                free(sys_p);
                if (!cap || !*cap) {
                    free(cap);
                    cap = rosie_strdup(img_rel ? "Visual slide snapshot captured." : "Audio moment bookmarked.");
                }
            }
            free(mid);

            bool saved_bm = false;
            g_mutex_lock(&eng->lock);
            if (eng->record.id && job->session_gen == eng->session_gen && cap) {
                rosie_meeting_append_bookmark(snap.vault_dir, &eng->record, job->offset_ms, img_rel, cap);
                set_flash_locked(eng, "★ Highlight saved", 2400);
                write_status_json_locked(eng);
                saved_bm = true;
            }
            if (job->session_gen == eng->session_gen) {
                eng->bookmarking = false;
            }
            g_mutex_unlock(&eng->lock);
            if (saved_bm) {
                fprintf(stderr, "rosie-meeting: bookmark saved at %lldms (img=%s)\n",
                        (long long)job->offset_ms, img_rel ? img_rel : "none");
                play_sfx(&snap.cfg, ROSIE_SFX_SENT);
            }
            free(img_rel);
            free(cap);
        } else if (job->kind == MJOB_ASK) {
            g_mutex_lock(&eng->lock);
            bool ask_ok = (job->session_gen == eng->session_gen && eng->record.id != NULL);
            int64_t live_ms = job->live_now_ms > 0 ? job->live_now_ms : elapsed_ms_locked(eng);
            char *qa_sys  = ask_ok ? rosie_meeting_build_qa_system() : NULL;
            char *qa_user = ask_ok ? rosie_meeting_build_qa_user_at(&eng->record, job->text, job->recent_ms, live_ms) : NULL;
            g_mutex_unlock(&eng->lock);

            char *ans = (qa_sys && qa_user) ? infer_text_smart(eng, &snap.cfg, qa_sys, qa_user, 384) : NULL;
            free(qa_sys);
            free(qa_user);

            const char *q_txt = (job->text && *job->text) ? job->text : "What did I miss?";
            const char *a_txt = (ans && *ans) ? ans : "Not enough transcript yet to answer.";

            bool applied_ask = false;
            g_mutex_lock(&eng->lock);
            if (job->session_gen == eng->session_gen) {
                rosie_strlcpy(eng->last_question, q_txt, sizeof(eng->last_question));
                rosie_strlcpy(eng->last_answer, a_txt, sizeof(eng->last_answer));
                eng->answer_updated_us = g_get_monotonic_time();
                eng->asking = false;
                if (eng->record.id && ans && *ans) {
                    rosie_meeting_append_qa(snap.vault_dir, &eng->record, live_ms, q_txt, a_txt);
                }
                write_status_json_locked(eng);
                applied_ask = true;
            }
            g_mutex_unlock(&eng->lock);
            if (applied_ask) {
                /* H-10: Never log raw meeting questions or answers to stderr/journalctl. */
                fprintf(stderr, "rosie-meeting: ask completed (q_len=%zu, a_len=%zu)\n",
                        strlen(q_txt), strlen(a_txt));
                play_sfx(&snap.cfg, ROSIE_SFX_SENT);
            }
            free(ans);
        } else if (job->kind == MJOB_LEARN_OWNER && job->pcm && job->pcm_len >= 32000u) {
            /* C-07: Passive owner adaptation ONLY when an explicit owner anchor ALREADY exists
             * AND Auto-Hush is NOT active (never auto-creates/locks OWNER from passive dictation!). */
            if (meeting_active_window_is_hushed()) {
                meeting_job_free(job);
                worker_cfg_snap_clear(&snap);
                continue;
            }
            float emb[ROSIE_SPK_MAX_DIM];
            uint32_t emb_dim = 0u;
            float quality = 0.0f;
            bool overlap = false;
            RosieSpeakerEncoder *learn_enc = meeting_ensure_spk_enc(eng);
            bool has_emb = rosie_spk_encoder_extract(learn_enc, job->pcm, job->pcm_len,
                                                     emb, &emb_dim, &quality, &overlap);
            if (has_emb && !overlap && quality >= 0.55f) {
                const char *be = rosie_spk_encoder_backend_name(learn_enc);
                g_mutex_lock(&eng->lock);
                if (!eng->active && eng->spk_vault_path) {
                    (void)rosie_spk_vault_load(&eng->spk_vault, eng->spk_vault_path);
                }
                const RosieSpeakerProfile *existing = rosie_spk_vault_find_owner(&eng->spk_vault, be);
                if (existing && existing->n_protos > 0u) {
                    char owner_nm[64];
                    rosie_strlcpy(owner_nm, existing->name, sizeof(owner_nm));
                    if (rosie_spk_vault_adapt(&eng->spk_vault, owner_nm, be, emb, emb_dim, false)) {
                        if (eng->spk_vault_path) {
                            (void)rosie_spk_vault_save(&eng->spk_vault, eng->spk_vault_path);
                        }
                        const RosieSpeakerProfile *updated = rosie_spk_vault_find_owner(&eng->spk_vault, be);
                        if (updated) {
                            fprintf(stderr,
                                    "rosie-speaker: auto-adapted owner voiceprint '%s' (%u/%u prototypes, %u samples, q=%.2f)\n",
                                    updated->name, updated->n_protos, (unsigned)ROSIE_SPK_MAX_PROTOS,
                                    updated->total_samples, (double)quality);
                        }
                    }
                }
                g_mutex_unlock(&eng->lock);
            }
        } else if (job->kind == MJOB_FINISH) {
            const char *tpl = (job->text && *job->text) ? job->text
                              : (snap.cfg.meeting_template ? snap.cfg.meeting_template : "general");
            bool skip_llm = rosie_str_ieq(tpl, "raw");

            /* Final retroactive global AHC pass + continuous voiceprint adaptation before summary! */
            char *title = NULL, *summary = NULL, *actions = NULL;
            size_t seg_n = 0u, note_n = 0u;
            char *sum_sys = NULL, *sum_user = NULL;
            g_mutex_lock(&eng->lock);
            bool fin_ok = (job->session_gen == eng->session_gen && eng->record.id != NULL);
            if (fin_ok) {
                if (snap.diarize_on) {
                    (void)apply_recluster_locked(eng, snap.vault_dir);
                    size_t adapted = rosie_spk_session_adapt_vault(&eng->spk_session,
                                                                   &eng->spk_vault,
                                                                   eng->spk_vault_path);
                    if (adapted > 0u) {
                        fprintf(stderr,
                                "rosie-speaker: auto-adapted %zu voiceprint prototype(s) from meeting\n",
                                adapted);
                    }
                }
                seg_n  = eng->record.segments.len;
                note_n = eng->record.notes.len;
                sum_sys  = (!skip_llm && (seg_n > 0u || note_n > 0u))
                         ? rosie_meeting_build_summary_system(&snap.cfg, tpl) : NULL;
                sum_user = (!skip_llm && (seg_n > 0u || note_n > 0u))
                         ? rosie_meeting_build_summary_user(&eng->record) : NULL;
            }
            g_mutex_unlock(&eng->lock);

            if (sum_sys && sum_user) {
                char *llm_out = infer_text_smart(eng, &snap.cfg, sum_sys, sum_user, 896);
                if (llm_out) {
                    rosie_meeting_parse_summary_output(llm_out, &title, &summary, &actions);
                    free(llm_out);
                }
            }
            free(sum_sys);
            free(sum_user);

            FinishDispatch *disp = NULL;
            char fin_id[64] = "";
            bool finished_current = false;
            g_mutex_lock(&eng->lock);
            if (job->session_gen == eng->session_gen) {
                finished_current = true;
                if (eng->record.id) {
                    rosie_strlcpy(fin_id, eng->record.id, sizeof(fin_id));
                    if (title || summary || actions) {
                        rosie_meeting_set_summary(snap.vault_dir, &eng->record, tpl, title, summary, actions);
                    } else {
                        rosie_meeting_export_markdown(snap.vault_dir, &eng->record);
                    }
                    if (job->done_cb) {
                        disp = (FinishDispatch *)calloc(1u, sizeof(FinishDispatch));
                        if (disp) {
                            disp->cb       = job->done_cb;
                            disp->userdata = job->done_userdata;
                            disp->id       = rosie_strdup(eng->record.id);
                            disp->title    = rosie_strdup(eng->record.title ? eng->record.title : eng->record.id);
                            disp->md_path  = rosie_meeting_md_path(snap.vault_dir, eng->record.id);
                        }
                    }
                }
                eng->active = false;
                eng->paused = false;
                eng->summarizing = false;
                rosie_meeting_record_clear(&eng->record);
                rosie_meeting_record_init(&eng->record);
                rosie_spk_session_clear(&eng->spk_session);
                write_status_json_locked(eng);
            }
            g_mutex_unlock(&eng->lock);

            if (finished_current) {
                /* H-10: Omit raw meeting title from default stderr/journalctl logs. */
                fprintf(stderr, "rosie-meeting: finished %s (%zu segs, tpl=%s)\n",
                        fin_id, seg_n, tpl);
                play_sfx(&snap.cfg, ROSIE_SFX_SENT);
                if (disp) g_idle_add_full(G_PRIORITY_DEFAULT, finish_dispatch_main, disp, NULL);
            }
            free(title);
            free(summary);
            free(actions);
        }

        meeting_job_free(job);
        worker_cfg_snap_clear(&snap);
    }
    return NULL;
}

/* =========================================================================
 * Public Engine Lifecycle & Controls
 * ========================================================================= */

static void prune_aux_threads_locked(VoxMeetingEngine *eng) {
    if (!eng || !eng->aux_threads) return;
    for (guint i = eng->aux_threads->len; i > 0u; i--) {
        AuxThreadEntry *e = (AuxThreadEntry *)g_ptr_array_index(eng->aux_threads, i - 1u);
        if (e && atomic_load_explicit(&e->done, memory_order_acquire)) {
            g_ptr_array_remove_index_fast(eng->aux_threads, i - 1u);
            if (e->thread) g_thread_join(e->thread);
            free(e);
        }
    }
}

VoxMeetingEngine *vox_meeting_engine_new(const VoxConfig *cfg, const VoxPaths *paths) {
    VoxMeetingEngine *eng = (VoxMeetingEngine *)calloc(1u, sizeof(VoxMeetingEngine));
    if (!eng) return NULL;
    g_mutex_init(&eng->lock);
    g_cond_init(&eng->job_cond);
    g_mutex_init(&eng->ingest_mu);
    g_cond_init(&eng->ingest_cond);
    g_mutex_init(&eng->aux_mu);
    eng->aux_threads = g_ptr_array_new();

    atomic_init(&eng->streams_ready, false);
    atomic_init(&eng->has_sys_stream, false);
    atomic_init(&eng->paused_atomic, false);
    atomic_init(&eng->chunker_fast_cc, 0);
    eng->sys_spsc = (MeetingRtSpsc *)calloc(1u, sizeof(MeetingRtSpsc));
    eng->mic_spsc = (MeetingRtSpsc *)calloc(1u, sizeof(MeetingRtSpsc));

    rosie_meeting_record_init(&eng->record);
    rosie_echo_gate_init(&eng->echo_gate);
    rosie_dual_mixer_init(&eng->mixer);
    rosie_track_chunker_init(&eng->mic_chunker);
    rosie_track_chunker_init(&eng->sys_chunker);

    /* Lazy speaker encoder: do NOT load a duplicate 28 MB campplus.onnx at daemon startup!
     * Loaded on demand only when an actual meeting/transcription/verification runs. */
    g_mutex_init(&eng->spk_enc_mu);
    eng->spk_enc        = NULL;
    eng->spk_vault_path = rosie_spk_vault_default_path();
    rosie_spk_vault_init(&eng->spk_vault);
    if (eng->spk_vault_path) (void)rosie_spk_vault_load(&eng->spk_vault, eng->spk_vault_path);

    eng->bm_ring  = (float *)calloc(BOOKMARK_RING_SAMPLES, sizeof(float));
    eng->sub_ring = (float *)calloc(SUBTITLE_RING_SAMPLES, sizeof(float));
    eng->hi_jobs  = g_queue_new();
    eng->jobs     = g_queue_new();
    atomic_init(&eng->stop_worker, false);
    atomic_init(&eng->cancel_llm, false);

    if (cfg) {
        vox_config_clone(&eng->cfg, cfg);
        eng->subtitle_mode = cfg->meeting_subtitles;
    } else {
        char *cpath = rosie_config_default_path();
        rosie_config_load(&eng->cfg, cpath, NULL, NULL);
        free(cpath);
    }
    if (paths) vox_paths_init(&eng->paths);
    eng->vault_dir = rosie_meeting_vault_dir(&eng->cfg);
    write_status_json_locked(eng);

    if (pthread_create(&eng->ingest_thread, NULL, meeting_ingest_thread_main, eng) == 0) {
        eng->ingest_running = true;
    }
    if (pthread_create(&eng->worker, NULL, meeting_worker_main, eng) == 0) {
        eng->worker_running = true;
    }
    return eng;
}

static void stop_streams_locked(VoxMeetingEngine *eng) {
    /* H-12: Drop `streams_ready` BEFORE stopping PipeWire callbacks so no new RT frames push. */
    atomic_store_explicit(&eng->streams_ready, false, memory_order_release);

    VoxAudioStream *ms = eng->mic_stream;
    RosieLoopbackStream *ss = eng->sys_stream;
    eng->mic_stream = NULL;
    eng->sys_stream = NULL;
    g_mutex_unlock(&eng->lock);

    if (ms && vox_audio_backend()->stop) vox_audio_backend()->stop(ms);
    if (ss && rosie_loopback_backend()->stop) rosie_loopback_backend()->stop(ss);

    /* Drain any buffered SPSC samples into chunkers & Opus archive before closing archive! */
    while (rt_spsc_avail(eng->sys_spsc) > 0u || rt_spsc_avail(eng->mic_spsc) > 0u) {
        ingest_drain_step(eng, true);
    }
    atomic_store_explicit(&eng->has_sys_stream, false, memory_order_release);
    g_mutex_lock(&eng->ingest_mu);
    RosieOpusArchive *ar = eng->archive;
    eng->archive = NULL;
    g_cond_broadcast(&eng->ingest_cond);
    g_mutex_unlock(&eng->ingest_mu);
    if (ar) rosie_opus_archive_close(ar);

    g_mutex_lock(&eng->lock);
}

void vox_meeting_engine_free(VoxMeetingEngine *eng) {
    if (!eng) return;
    atomic_store(&eng->cancel_llm, true);
    atomic_store(&eng->stop_worker, true);

    g_mutex_lock(&eng->lock);
    stop_streams_locked(eng);
    g_cond_broadcast(&eng->job_cond);
    g_mutex_unlock(&eng->lock);

    g_mutex_lock(&eng->ingest_mu);
    g_cond_broadcast(&eng->ingest_cond);
    g_mutex_unlock(&eng->ingest_mu);

    if (eng->ingest_running) {
        pthread_join(eng->ingest_thread, NULL);
        eng->ingest_running = false;
    }
    if (eng->worker_running) {
        pthread_join(eng->worker, NULL);
        eng->worker_running = false;
    }

    /* C-12: Join ALL tracked RPC & file-transcribe threads BEFORE destroying mutexes or freeing eng! */
    g_mutex_lock(&eng->aux_mu);
    GPtrArray *to_join = eng->aux_threads;
    eng->aux_threads = NULL;
    g_mutex_unlock(&eng->aux_mu);
    if (to_join) {
        for (guint i = 0u; i < to_join->len; i++) {
            AuxThreadEntry *e = (AuxThreadEntry *)g_ptr_array_index(to_join, i);
            if (e) {
                if (e->thread) g_thread_join(e->thread);
                free(e);
            }
        }
        g_ptr_array_free(to_join, TRUE);
    }

    if (eng->hi_jobs) {
        while (!g_queue_is_empty(eng->hi_jobs)) meeting_job_free((MeetingJob *)g_queue_pop_head(eng->hi_jobs));
        g_queue_free(eng->hi_jobs);
    }
    if (eng->jobs) {
        while (!g_queue_is_empty(eng->jobs)) meeting_job_free((MeetingJob *)g_queue_pop_head(eng->jobs));
        g_queue_free(eng->jobs);
    }
    rosie_track_chunker_clear(&eng->mic_chunker);
    rosie_track_chunker_clear(&eng->sys_chunker);
    rosie_spk_session_clear(&eng->spk_session);
    rosie_spk_vault_clear(&eng->spk_vault);
    rosie_spk_encoder_free(eng->spk_enc);
    g_mutex_clear(&eng->spk_enc_mu);
    free(eng->spk_vault_path);
    rosie_meeting_record_clear(&eng->record);
    rosie_config_clear(&eng->cfg);
    vox_paths_clear(&eng->paths);
    free(eng->vault_dir);
    free(eng->bm_ring);
    free(eng->sub_ring);
    free(eng->sys_spsc);
    free(eng->mic_spsc);
    g_mutex_clear(&eng->aux_mu);
    g_cond_clear(&eng->ingest_cond);
    g_mutex_clear(&eng->ingest_mu);
    g_cond_clear(&eng->job_cond);
    g_mutex_clear(&eng->lock);
    free(eng);
}

void vox_meeting_engine_set_brain(VoxMeetingEngine *eng, VoxMeetingBrainFn fn, void *userdata) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    eng->brain_fn = fn;
    eng->brain_ud = userdata;
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_engine_set_veil(VoxMeetingEngine *eng, VoxMeetingVeilFn fn, void *userdata) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    eng->veil_fn = fn;
    eng->veil_ud = userdata;
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_engine_reload_config(VoxMeetingEngine *eng, const VoxConfig *cfg) {
    if (!eng || !cfg) return;
    g_mutex_lock(&eng->lock);
    rosie_config_clear(&eng->cfg);
    vox_config_clone(&eng->cfg, cfg);
    free(eng->vault_dir);
    eng->vault_dir = rosie_meeting_vault_dir(&eng->cfg);
    if (!eng->active) eng->subtitle_mode = cfg->meeting_subtitles;
    g_mutex_unlock(&eng->lock);
}

bool vox_meeting_start(VoxMeetingEngine *eng, RosieMeetingCaptureMode mode_override, bool use_override) {
    if (!eng) return false;
    g_mutex_lock(&eng->lock);
    if (eng->active || eng->summarizing) {
        g_mutex_unlock(&eng->lock);
        return false;
    }

    RosieMeetingCaptureMode mode = use_override ? mode_override : eng->cfg.meeting_capture_mode;
    bool archive = eng->cfg.meeting_archive_audio;
    const char *tpl = eng->cfg.meeting_template ? eng->cfg.meeting_template : "general";

    if (!rosie_meeting_create(eng->vault_dir, mode, tpl, archive, &eng->record)) {
        fprintf(stderr, "rosie-meeting: failed to create meeting record in %s\n", eng->vault_dir);
        g_mutex_unlock(&eng->lock);
        return false;
    }

    /* H-12: Keep `streams_ready = false` until BOTH streams are assigned below! */
    atomic_store_explicit(&eng->streams_ready, false, memory_order_release);
    atomic_store_explicit(&eng->has_sys_stream, false, memory_order_release);
    atomic_store_explicit(&eng->paused_atomic, false, memory_order_release);

    /* Reload latest voiceprint vault & init fresh two-phase AHC session */
    RosieSpeakerEncoder *start_enc = meeting_ensure_spk_enc(eng);
    if (eng->spk_vault_path) (void)rosie_spk_vault_load(&eng->spk_vault, eng->spk_vault_path);
    const RosieSpeakerProfile *own_pr = rosie_spk_vault_find_owner(&eng->spk_vault, NULL);
    rosie_spk_session_clear(&eng->spk_session);
    rosie_spk_session_init(&eng->spk_session,
                           rosie_spk_encoder_backend_name(start_enc),
                           rosie_spk_encoder_dim(start_enc),
                           (own_pr && own_pr->name[0]) ? own_pr->name : "You");
    eng->segs_since_recluster = 0u;
    eng->you_self_enrolled = 0;
    eng->dropped_chunks = 0u;
    eng->dropped_ms_accum = 0;
    eng->last_drop_warn_us = 0;
    rosie_slide_watcher_init(&eng->slide_watcher);
    rosie_moment_watcher_init(&eng->moment_watcher);
    eng->next_slide_probe_us = g_get_monotonic_time() + 5000000LL;
    eng->asr_prev_tail[0] = '\0';
    eng->last_transcript[0] = '\0';

    eng->bm_ring_pos = 0u;
    eng->bm_ring_filled = false;
    eng->sub_ring_pos = 0u;
    eng->sub_ring_new = 0u;
    eng->subtitle_text[0] = '\0';
    eng->last_answer[0] = '\0';
    eng->last_question[0] = '\0';
    eng->capture_mode = mode;
    eng->subtitle_mode = eng->cfg.meeting_subtitles;
    tune_chunkers_locked(eng);
    eng->paused = false;
    eng->paused_accum_ms = 0;
    eng->pause_started_us = 0;
    eng->start_mono_us = g_get_monotonic_time();
    eng->you_level = 0.0f;
    eng->other_level = 0.0f;
    eng->session_gen++;
    uint64_t my_gen = eng->session_gen;
    eng->active = true;
    atomic_store(&eng->cancel_llm, false);

    char *apath = (archive && eng->record.audio_rel)
                ? rosie_meeting_audio_path(eng->vault_dir, &eng->record) : NULL;

    set_flash_locked(eng, mode == ROSIE_MEETING_DUAL ? "Meeting live · Dual" : "System capture live", 2200);
    bool sfx_on = eng->cfg.audio_sound_effects;
    float sfx_vol = eng->cfg.audio_sound_volume;
    char rec_id[64] = "";
    rosie_strlcpy(rec_id, eng->record.id ? eng->record.id : "", sizeof(rec_id));
    size_t n_profiles = eng->spk_vault.count;
    g_mutex_unlock(&eng->lock);

    /* Reset audio DSP, SPSC rings, and open .vma archive under `ingest_mu` (outside `eng->lock`!). */
    g_mutex_lock(&eng->ingest_mu);
    rt_spsc_reset(eng->sys_spsc);
    rt_spsc_reset(eng->mic_spsc);
    rosie_echo_gate_init(&eng->echo_gate);
    rosie_dual_mixer_init(&eng->mixer);
    rosie_track_chunker_clear(&eng->mic_chunker);
    rosie_track_chunker_init(&eng->mic_chunker);
    rosie_track_chunker_clear(&eng->sys_chunker);
    rosie_track_chunker_init(&eng->sys_chunker);
    apply_chunker_tuning_ingest_locked(eng);
    if (eng->archive) {
        rosie_opus_archive_close(eng->archive);
        eng->archive = NULL;
    }
    if (apath) {
        eng->archive = rosie_opus_archive_create(apath);
        free(apath);
    }
    g_mutex_unlock(&eng->ingest_mu);

    /* Start PipeWire streams outside BOTH locks so RT callbacks never deadlock */
    RosieLoopbackStream *ss = rosie_loopback_backend()->start
        ? rosie_loopback_backend()->start(on_sys_samples, eng) : NULL;
    VoxAudioStream *ms = (mode == ROSIE_MEETING_DUAL && vox_audio_backend()->start)
        ? vox_audio_backend()->start(on_mic_samples, eng) : NULL;

    /* Fail loudly if BOTH audio streams failed to open — never pretend to record silence! */
    if (!ss && !ms) {
        fprintf(stderr, "rosie-meeting: failed to open PipeWire audio streams (mode=%s)\n",
                rosie_meeting_capture_name(mode));
        g_mutex_lock(&eng->ingest_mu);
        if (eng->archive) { rosie_opus_archive_close(eng->archive); eng->archive = NULL; }
        g_mutex_unlock(&eng->ingest_mu);

        g_mutex_lock(&eng->lock);
        if (eng->active && eng->session_gen == my_gen) {
            if (eng->record.id) rosie_meeting_delete(eng->vault_dir, eng->record.id);
            rosie_meeting_record_clear(&eng->record);
            rosie_meeting_record_init(&eng->record);
            eng->active = false;
            set_flash_locked(eng, "Audio capture failed", 3000);
            write_status_json_locked(eng);
        }
        g_mutex_unlock(&eng->lock);
        return false;
    }

    g_mutex_lock(&eng->lock);
    if (!eng->active || eng->session_gen != my_gen) {
        /* Session was cancelled or restarted mid-start: stop newly opened streams to avoid leak! */
        g_mutex_unlock(&eng->lock);
        if (ss && rosie_loopback_backend()->stop) rosie_loopback_backend()->stop(ss);
        if (ms && vox_audio_backend()->stop)      vox_audio_backend()->stop(ms);
        return false;
    }
    eng->sys_stream = ss;
    eng->mic_stream = ms;
    /* H-12: Release barrier ONLY after BOTH `sys_stream` and `mic_stream` are assigned! */
    atomic_store_explicit(&eng->has_sys_stream, ss != NULL, memory_order_release);
    atomic_store_explicit(&eng->streams_ready, true, memory_order_release);
    write_status_json_locked(eng);
    g_cond_signal(&eng->job_cond); /* wake worker so autonomous slide watcher begins its 4s cycle */
    g_mutex_unlock(&eng->lock);

    g_mutex_lock(&eng->ingest_mu);
    g_cond_signal(&eng->ingest_cond); /* wake audio ingest thread from idle */
    g_mutex_unlock(&eng->ingest_mu);

    fprintf(stderr, "rosie-meeting: started %s (mode=%s, sys=%d, mic=%d, speaker=%s, profiles=%zu)\n",
            rec_id, rosie_meeting_capture_name(mode), ss != NULL, ms != NULL,
            rosie_spk_encoder_backend_name(eng->spk_enc), n_profiles);
    if (sfx_on) rosie_synth_play(ROSIE_SFX_START, sfx_vol);
    return true;
}

bool vox_meeting_start_subtitles(VoxMeetingEngine *eng) {
    if (!eng) return false;
    if (vox_meeting_is_active(eng)) {
        vox_meeting_cycle_subtitles(eng);
        return true;
    }
    if (!vox_meeting_start(eng, ROSIE_MEETING_SYSTEM, true)) return false;
    g_mutex_lock(&eng->lock);
    RosieSubtitleMode m = (eng->cfg.meeting_subtitles == ROSIE_SUB_TRANSLATE)
        ? ROSIE_SUB_TRANSLATE : ROSIE_SUB_ORIGINAL;
    eng->subtitle_mode = m;
    tune_chunkers_locked(eng);
    set_flash_locked(eng, m == ROSIE_SUB_TRANSLATE ? "Live Subtitles · Translate" : "Live Subtitles · System", 2400);
    g_mutex_unlock(&eng->lock);
    return true;
}

void vox_meeting_toggle_pause(VoxMeetingEngine *eng) {
    if (!eng) return;
    bool flush_now = false;
    g_mutex_lock(&eng->lock);
    if (!eng->active || eng->summarizing) { g_mutex_unlock(&eng->lock); return; }
    if (!eng->paused) {
        eng->paused = true;
        atomic_store_explicit(&eng->paused_atomic, true, memory_order_release);
        eng->pause_started_us = g_get_monotonic_time();
        set_flash_locked(eng, "Meeting paused", 1800);
        flush_now = true;
    } else {
        if (eng->pause_started_us > 0) {
            eng->paused_accum_ms += (g_get_monotonic_time() - eng->pause_started_us) / 1000;
            eng->pause_started_us = 0;
        }
        eng->paused = false;
        atomic_store_explicit(&eng->paused_atomic, false, memory_order_release);
        set_flash_locked(eng, "Meeting resumed", 1800);
    }
    write_status_json_locked(eng);
    bool sfx_on = eng->cfg.audio_sound_effects;
    float sfx_vol = eng->cfg.audio_sound_volume;
    g_mutex_unlock(&eng->lock);

    if (flush_now) {
        /* Flush any buffered in-flight speech cleanly BEFORE pausing so resuming never stitches
         * pre-pause + post-pause audio into a corrupted/hallucinated segment! */
        flush_chunkers_to_queue_unlocked(eng);
    }
    if (sfx_on) rosie_synth_play(ROSIE_SFX_PAUSE, sfx_vol);
}

void vox_meeting_set_dictation_duck(VoxMeetingEngine *eng, bool active) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    eng->dictation_duck = active;
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_cycle_subtitles(VoxMeetingEngine *eng) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    eng->subtitle_mode = (RosieSubtitleMode)(((int)eng->subtitle_mode + 1) % 3);
    tune_chunkers_locked(eng);
    const char *msg = (eng->subtitle_mode == ROSIE_SUB_ORIGINAL) ? "Subtitles · Original"
                    : (eng->subtitle_mode == ROSIE_SUB_TRANSLATE) ? "Subtitles · Translate"
                    : "Subtitles · Off";
    if (eng->subtitle_mode == ROSIE_SUB_OFF) eng->subtitle_text[0] = '\0';
    set_flash_locked(eng, msg, 1800);
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_set_subtitles(VoxMeetingEngine *eng, RosieSubtitleMode mode) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    eng->subtitle_mode = mode;
    tune_chunkers_locked(eng);
    if (mode == ROSIE_SUB_OFF) eng->subtitle_text[0] = '\0';
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_add_note(VoxMeetingEngine *eng, const char *note_text) {
    if (!eng || !note_text || !*note_text) return;
    g_mutex_lock(&eng->lock);
    if (!eng->active || !eng->record.id) { g_mutex_unlock(&eng->lock); return; }
    int64_t ms = elapsed_ms_locked(eng);
    rosie_meeting_append_note(eng->vault_dir, &eng->record, ms, note_text);
    set_flash_locked(eng, "✎ Note saved", 2000);
    write_status_json_locked(eng);
    bool sfx_on = eng->cfg.audio_sound_effects;
    float sfx_vol = eng->cfg.audio_sound_volume;
    g_mutex_unlock(&eng->lock);
    /* H-10: Never log raw Quick Note text to stderr/journalctl. */
    fprintf(stderr, "rosie-meeting: note saved at %lldms (len=%zu)\n", (long long)ms, strlen(note_text));
    if (sfx_on) rosie_synth_play(ROSIE_SFX_SENT, sfx_vol);
}

size_t vox_meeting_rename_speaker(VoxMeetingEngine *eng, const char *old_name, const char *new_name) {
    if (!eng || !old_name || !*old_name || !new_name || !*new_name) return 0u;
    g_mutex_lock(&eng->lock);
    size_t updated = 0u;
    if (eng->active && eng->record.id) {
        (void)rosie_spk_session_rename_and_enroll(&eng->spk_session, old_name, new_name,
                                                  &eng->spk_vault, eng->spk_vault_path);
        updated = rosie_meeting_rename_speaker(eng->vault_dir, &eng->record, old_name, new_name);
        if (updated > 0u) {
            char msg[96];
            snprintf(msg, sizeof(msg), "%s -> %s", old_name, new_name);
            set_flash_locked(eng, msg, 2400);
            write_status_json_locked(eng);
        }
    }
    g_mutex_unlock(&eng->lock);
    return updated;
}

void vox_meeting_learn_owner_voice_async(VoxMeetingEngine *eng, const float *pcm, size_t n_samples) {
    if (!eng || !pcm || n_samples < 32000u) return;
    /* C-07: Never learn owner voiceprint while Auto-Hush is active! */
    if (meeting_active_window_is_hushed()) return;
    g_mutex_lock(&eng->lock);
    bool skip = (eng->active || !eng->cfg.meeting_diarize || g_queue_get_length(eng->jobs) > 4u);
    g_mutex_unlock(&eng->lock);
    if (skip) return;

    /* Copy at most 6.0 s from the middle of the utterance (skips key-press/release edges) */
    const size_t max_n = ROSIE_MEETING_SR * 6u;
    size_t take = (n_samples > max_n) ? max_n : n_samples;
    size_t off  = (n_samples > max_n) ? ((n_samples - max_n) / 2u) : 0u;
    float *copy = (float *)malloc(take * sizeof(float));
    if (!copy) return;
    memcpy(copy, pcm + off, take * sizeof(float));

    MeetingJob *j = (MeetingJob *)calloc(1u, sizeof(MeetingJob));
    if (!j) { free(copy); return; }
    j->kind    = MJOB_LEARN_OWNER;
    j->pcm     = copy;
    j->pcm_len = take;
    g_mutex_lock(&eng->lock);
    if (!eng->active && eng->cfg.meeting_diarize && g_queue_get_length(eng->jobs) <= 4u) {
        enqueue_job_locked(eng, j, false);
        j = NULL;
    }
    g_mutex_unlock(&eng->lock);
    if (j) meeting_job_free(j);
}

bool vox_meeting_verify_owner_pcm(VoxMeetingEngine *eng, const float *pcm, size_t n_samples,
                                  float *sim_out, float *margin_out) {
    if (sim_out) *sim_out = 0.0f;
    if (margin_out) *margin_out = 0.0f;
    if (!eng || !pcm || n_samples < 16000u) return false;

    RosieSpeakerVault vcopy;
    rosie_spk_vault_init(&vcopy);
    g_mutex_lock(&eng->lock);
    bool copied = rosie_spk_vault_copy(&vcopy, &eng->spk_vault);
    g_mutex_unlock(&eng->lock);
    if (!copied) {
        rosie_spk_vault_clear(&vcopy);
        return false;
    }

    const RosieSpeakerProfile *own_v = rosie_spk_vault_find_owner(&vcopy, NULL);
    const char *own_nm = (own_v && own_v->name[0]) ? own_v->name : "You";
    RosieSpeakerEncoder *ver_enc = meeting_ensure_spk_enc(eng);
    bool ok = rosie_spk_verify_speaker(ver_enc, &vcopy, own_nm, pcm, n_samples, sim_out, margin_out);
    rosie_spk_vault_clear(&vcopy);
    return ok;
}

static void trigger_bookmark_internal(VoxMeetingEngine *eng, bool is_auto) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    if (!eng->active || !eng->record.id || eng->bookmarking) {
        g_mutex_unlock(&eng->lock);
        return;
    }
    uint64_t my_gen = eng->session_gen;
    eng->bookmarking = true;
    int64_t ms = elapsed_ms_locked(eng);
    if (!is_auto) rosie_slide_watcher_note_manual(&eng->slide_watcher, ms);
    size_t pcm_len = 0u;
    float *pcm = snapshot_ring(eng->bm_ring, BOOKMARK_RING_SAMPLES,
                               eng->bm_ring_pos, eng->bm_ring_filled, &pcm_len);
    set_flash_locked(eng, is_auto ? "★ Auto-captured slide" : "★ Capturing slide…", 2600);
    bool sfx_on = !is_auto && eng->cfg.audio_sound_effects;
    float sfx_vol = eng->cfg.audio_sound_volume;
    VoxMeetingVeilFn vfn = eng->veil_fn;
    void            *vud = eng->veil_ud;
    g_mutex_unlock(&eng->lock);

    if (sfx_on) rosie_synth_play(ROSIE_SFX_WAKE, sfx_vol);

    /* Auto-Hush Privacy Gate BEFORE screen capture (for BOTH manual and auto bookmarks!) */
    RosieScreenImage img = {0};
    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    char hush_reason[64] = "";
    bool hushed_before = rosie_privacy_is_sensitive_window(
        wctx.app_class, wctx.title, hush_reason, sizeof(hush_reason)
    );
    vox_compositor_clear(&wctx);

    if (hushed_before) {
        fprintf(stderr, "rosie-privacy: auto-hush active (%s) — skipping meeting bookmark screen capture\n",
                hush_reason[0] ? hush_reason : "sensitive window");
    } else {
        /* Veil Rosie's own overlays before taking slide screenshot so Rosie NEVER screenshots herself! */
        bool veiled = (vfn && vfn(true, vud));
        if (veiled) rosie_sleep_ms(30);

        const RosieScreenBackend *scr = rosie_screen_backend();
        if (scr && scr->capture_active_window) {
            scr->capture_active_window(800, &img);
        }
        if (veiled) (void)vfn(false, vud);

        /* Re-verify Auto-Hush immediately AFTER capture (closes focus-change TOCTOU race!) */
        VoxWindowContext after_ctx = {0};
        vox_compositor_query_active(&after_ctx);
        char after_reason[64] = "";
        bool hushed_after = rosie_privacy_is_sensitive_window(
            after_ctx.app_class, after_ctx.title, after_reason, sizeof(after_reason)
        );
        vox_compositor_clear(&after_ctx);
        if (hushed_after) {
            fprintf(stderr, "rosie-privacy: auto-hush triggered after capture (%s) — discarding frame\n",
                    after_reason[0] ? after_reason : "sensitive window");
            rosie_screen_image_clear(&img);
        }
    }

    if (is_auto && !img.rgb) {
        free(pcm);
        g_mutex_lock(&eng->lock);
        if (eng->session_gen == my_gen) eng->bookmarking = false;
        g_mutex_unlock(&eng->lock);
        return;
    }

    MeetingJob *j = (MeetingJob *)calloc(1u, sizeof(MeetingJob));
    if (!j) {
        free(pcm);
        rosie_screen_image_clear(&img);
        g_mutex_lock(&eng->lock);
        if (eng->session_gen == my_gen) eng->bookmarking = false;
        g_mutex_unlock(&eng->lock);
        return;
    }
    j->kind        = MJOB_BOOKMARK;
    j->session_gen = my_gen;
    j->pcm         = pcm;
    j->pcm_len     = pcm_len;
    j->offset_ms   = ms;
    j->screen_img  = img;

    g_mutex_lock(&eng->lock);
    if (!eng->active || eng->session_gen != my_gen) {
        g_mutex_unlock(&eng->lock);
        meeting_job_free(j);
        return;
    }
    enqueue_job_locked(eng, j, true); /* High priority! */
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_trigger_bookmark(VoxMeetingEngine *eng) {
    trigger_bookmark_internal(eng, false);
}

void vox_meeting_ask(VoxMeetingEngine *eng, const char *question, int64_t recent_only_ms) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    if (!eng->active || !eng->record.id) { g_mutex_unlock(&eng->lock); return; }
    eng->asking = true;
    int64_t live_ms = elapsed_ms_locked(eng);
    set_flash_locked(eng, "Thinking…", 4000);

    MeetingJob *j = (MeetingJob *)calloc(1u, sizeof(MeetingJob));
    if (j) {
        j->kind        = MJOB_ASK;
        j->text        = rosie_strdup((question && *question) ? question : "Summarize what I just missed in 3 short bullets.");
        j->recent_ms   = recent_only_ms;
        j->live_now_ms = live_ms;
        enqueue_job_locked(eng, j, true); /* High priority! */
    } else {
        eng->asking = false;
    }
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_clear_answer(VoxMeetingEngine *eng) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    eng->last_answer[0] = '\0';
    eng->last_question[0] = '\0';
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_finish(VoxMeetingEngine *eng, const char *template_name, VoxMeetingDoneCb on_done, void *userdata) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    if (!eng->active || eng->summarizing) { g_mutex_unlock(&eng->lock); return; }
    eng->summarizing = true;
    eng->record.duration_ms = elapsed_ms_locked(eng);
    set_flash_locked(eng, "Summarizing meeting…", 15000);
    write_status_json_locked(eng);

    stop_streams_locked(eng);
    g_mutex_unlock(&eng->lock);

    flush_chunkers_to_queue_unlocked(eng);

    g_mutex_lock(&eng->lock);
    /* Finish runs AFTER all pending chunks drain (enqueue on normal queue tail!) */
    MeetingJob *fj = (MeetingJob *)calloc(1u, sizeof(MeetingJob));
    if (fj) {
        fj->kind          = MJOB_FINISH;
        fj->text          = template_name ? rosie_strdup(template_name) : NULL;
        fj->done_cb       = on_done;
        fj->done_userdata = userdata;
        enqueue_job_locked(eng, fj, false);
    }
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_cancel(VoxMeetingEngine *eng) {
    if (!eng) return;
    atomic_store(&eng->cancel_llm, true);
    g_mutex_lock(&eng->lock);
    stop_streams_locked(eng);
    while (!g_queue_is_empty(eng->hi_jobs)) meeting_job_free((MeetingJob *)g_queue_pop_head(eng->hi_jobs));
    while (!g_queue_is_empty(eng->jobs))    meeting_job_free((MeetingJob *)g_queue_pop_head(eng->jobs));
    if (eng->record.id) {
        rosie_meeting_delete(eng->vault_dir, eng->record.id);
    }
    rosie_meeting_record_clear(&eng->record);
    rosie_meeting_record_init(&eng->record);
    rosie_spk_session_clear(&eng->spk_session);
    eng->session_gen++;
    eng->active = false;
    eng->paused = false;
    atomic_store_explicit(&eng->paused_atomic, false, memory_order_release);
    eng->dropped_chunks = 0u;
    eng->dropped_ms_accum = 0;
    eng->last_drop_warn_us = 0;
    eng->summarizing = false;
    eng->asking = false;
    eng->bookmarking = false;
    write_status_json_locked(eng);
    bool sfx_on = eng->cfg.audio_sound_effects;
    float sfx_vol = eng->cfg.audio_sound_volume;
    g_mutex_unlock(&eng->lock);
    fprintf(stderr, "rosie-meeting: cancelled & discarded live meeting draft\n");
    if (sfx_on) rosie_synth_play(ROSIE_SFX_CANCEL, sfx_vol);
}

void vox_meeting_snapshot(VoxMeetingEngine *eng, VoxMeetingSnapshot *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!eng) return;

    g_mutex_lock(&eng->lock);
    out->active              = eng->active;
    out->paused              = eng->paused;
    out->summarizing         = eng->summarizing;
    out->asking              = eng->asking;
    out->bookmarking         = eng->bookmarking;
    out->capture_mode        = eng->capture_mode;
    out->subtitle_mode       = eng->subtitle_mode;
    out->elapsed_ms          = elapsed_ms_locked(eng);
    out->you_level           = eng->you_level;
    out->other_level         = eng->other_level;
    out->segment_count       = eng->record.segments.len;
    out->note_count          = eng->record.notes.len;
    out->bookmark_count      = eng->record.bookmarks.len;
    rosie_strlcpy(out->meeting_id, eng->record.id ? eng->record.id : "", sizeof(out->meeting_id));
    rosie_strlcpy(out->title, eng->record.title ? eng->record.title : "", sizeof(out->title));
    rosie_strlcpy(out->subtitle_text, eng->subtitle_text, sizeof(out->subtitle_text));
    rosie_strlcpy(out->subtitle_speaker, eng->subtitle_speaker, sizeof(out->subtitle_speaker));
    out->subtitle_updated_us = eng->subtitle_updated_us;
    rosie_strlcpy(out->last_transcript, eng->last_transcript, sizeof(out->last_transcript));
    rosie_strlcpy(out->last_answer, eng->last_answer, sizeof(out->last_answer));
    rosie_strlcpy(out->last_question, eng->last_question, sizeof(out->last_question));
    out->answer_updated_us   = eng->answer_updated_us;
    if (g_get_monotonic_time() <= eng->flash_until_us) {
        rosie_strlcpy(out->flash_msg, eng->flash_msg, sizeof(out->flash_msg));
        out->flash_until_us = eng->flash_until_us;
    }
    g_mutex_unlock(&eng->lock);
}

bool vox_meeting_is_active(VoxMeetingEngine *eng) {
    if (!eng) return false;
    g_mutex_lock(&eng->lock);
    bool a = eng->active || eng->summarizing;
    g_mutex_unlock(&eng->lock);
    return a;
}

/* =========================================================================
 * Vault Operations, Cancellable Playback & Neural-Diarized File Transcribe
 * ========================================================================= */

char *vox_meeting_vault_ask(const VoxConfig *cfg, const RosieMeetingRecord *rec, const char *question) {
    if (!cfg || !rec || !question || !*question) return NULL;
    /* Try warm running daemon first (0 cold-load, uses dynamic Qwen3.5-9B Brain!) */
    if (rec->id) {
        char *daemon_ans = vox_meeting_rpc_vault_ask_via_daemon(rec->id, question);
        if (daemon_ans) return daemon_ans;
    }
    char *sys_p = rosie_meeting_build_qa_system();
    char *usr_p = rosie_meeting_build_qa_user(rec, question, 0);
    char *ans   = infer_text_smart(NULL, cfg, sys_p, usr_p, 384);
    free(sys_p);
    free(usr_p);
    return ans;
}

bool vox_meeting_vault_resummarize(
    const VoxConfig    *cfg,
    const char         *vault_dir,
    RosieMeetingRecord *rec,
    const char         *template_name
) {
    if (!cfg || !vault_dir || !rec || !rec->id) return false;
    const char *tpl = (template_name && *template_name) ? template_name : "general";
    if (vox_meeting_rpc_vault_resummarize_via_daemon(rec->id, tpl)) {
        (void)rosie_meeting_load(vault_dir, rec->id, rec);
        return true;
    }
    char *sys_p = rosie_meeting_build_summary_system(cfg, tpl);
    char *usr_p = rosie_meeting_build_summary_user(rec);
    char *raw   = infer_text_smart(NULL, cfg, sys_p, usr_p, 896);
    free(sys_p);
    free(usr_p);
    if (!raw) return false;

    char *title = NULL, *summary = NULL, *actions = NULL;
    rosie_meeting_parse_summary_output(raw, &title, &summary, &actions);
    free(raw);
    bool ok = rosie_meeting_set_summary(vault_dir, rec, tpl, title, summary, actions);
    free(title);
    free(summary);
    free(actions);
    return ok;
}

bool vox_meeting_vault_play_slice_cancellable(
    const char               *vault_dir,
    const RosieMeetingRecord *rec,
    int64_t                   start_ms,
    int64_t                   duration_ms,
    const atomic_bool        *cancel
) {
    if (!vault_dir || !rec || !rec->audio_rel) return false;
    const RosieSoundBackend *sb = rosie_sound_backend();
    if (!sb) return false;

    char *apath = rosie_meeting_audio_path(vault_dir, rec);
    if (!apath) return false;
    float *pcm = NULL;
    size_t len = 0u;
    bool ok = rosie_opus_archive_read_range(apath, start_ms, duration_ms, &pcm, &len);
    free(apath);
    if (!ok || !pcm || len == 0u) { free(pcm); return false; }

    bool played = false;
    if (cancel && sb->play_pcm_blocking) {
        played = sb->play_pcm_blocking(pcm, len, ROSIE_MEETING_SR, cancel);
    } else if (sb->play_pcm) {
        played = sb->play_pcm(pcm, len, ROSIE_MEETING_SR);
    }
    free(pcm);
    return played;
}

bool vox_meeting_vault_play_slice(
    const char               *vault_dir,
    const RosieMeetingRecord *rec,
    int64_t                   start_ms,
    int64_t                   duration_ms
) {
    return vox_meeting_vault_play_slice_cancellable(vault_dir, rec, start_ms,
                                                    duration_ms > 0 ? duration_ms : 0, NULL);
}

static void process_file_chunk_subturns(
    const VoxConfig         *cfg,
    const char              *vault_dir,
    RosieMeetingRecord      *rec,
    RosieSpeakerEncoder     *enc,
    RosieSpkSession         *spk_sess,
    const RosieSpeakerVault *vault,
    RosieMomentWatcher      *mw,
    const char              *sys_p,
    char                    *prev_tail,
    size_t                   prev_tail_cap,
    const float             *cpcm,
    size_t                   clen,
    int64_t                  cms,
    bool                     quiet,
    atomic_bool             *never_cancel
) {
    RosieSpkSpan spans[ROSIE_SPK_MAX_SPLITS];
    size_t n_spans = 1u;
    spans[0].start_sample = 0u;
    spans[0].end_sample   = clen;
    if (cfg->meeting_diarize && clen >= 70400u) {
        n_spans = rosie_spk_detect_turn_splits(enc, cpcm, clen, spans, ROSIE_SPK_MAX_SPLITS);
    }

    for (size_t sp = 0u; sp < n_spans; sp++) {
        const float *sub_pcm = cpcm + spans[sp].start_sample;
        size_t       sub_len = spans[sp].end_sample - spans[sp].start_sample;
        if (sub_len < 4800u) continue;
        int64_t sub_ms = cms + (int64_t)((spans[sp].start_sample * 1000u) / ROSIE_MEETING_SR);

        char spk[64] = "Speaker";
        float emb[ROSIE_SPK_MAX_DIM];
        uint32_t edim = 0u;
        float q = 0.5f;
        bool ov = false;
        bool got_e = cfg->meeting_diarize &&
                     rosie_spk_encoder_extract(enc, sub_pcm, sub_len, emb, &edim, &q, &ov);

        char *txt = infer_audio_chunk(cfg, sys_p, prev_tail, sub_pcm, sub_len, never_cancel, 256);
        if (txt && *txt) {
            int64_t dur_ms = (int64_t)((sub_len * 1000u) / ROSIE_MEETING_SR);
            if (cfg->meeting_diarize) {
                rosie_spk_session_add_obs(spk_sess, rec->segments.len,
                                          got_e ? emb : NULL, got_e ? edim : 0u,
                                          (float)dur_ms / 1000.0f, q, false, ov,
                                          vault, spk, sizeof(spk), NULL);
            }
            rosie_meeting_append_segment(vault_dir, rec, sub_ms, dur_ms, spk, txt);
            char moment_lbl[256] = "";
            if (mw && rosie_moment_watcher_eval(mw, sub_ms, spk, txt, moment_lbl, sizeof(moment_lbl)) != ROSIE_MOMENT_NONE &&
                moment_lbl[0]) {
                (void)rosie_meeting_append_note(vault_dir, rec, sub_ms, moment_lbl);
            }
            size_t tl = strlen(txt);
            rosie_strlcpy(prev_tail, (tl > 120u) ? (txt + tl - 120u) : txt, prev_tail_cap);
            if (!quiet) {
                char tb[24];
                rosie_meeting_fmt_time(sub_ms, tb, sizeof(tb));
                printf("  [%s] %s: %s\n", tb, spk, txt);
            }
        }
        free(txt);
    }
}

static int transcribe_file_internal(VoxMeetingEngine *eng_opt,
                                    const VoxConfig  *cfg,
                                    const char       *file_path,
                                    const char       *template_name,
                                    char             *out_id_buf,
                                    size_t            out_id_cap) {
    if (out_id_buf && out_id_cap > 0u) out_id_buf[0] = '\0';
    if (!cfg || !file_path || !*file_path) {
        fprintf(stderr, "Usage: rosie meeting transcribe <audio-or-video-file> [--template <name>]\n");
        return 1;
    }

    float *pcm = NULL;
    size_t total = 0u;
    if (!rosie_meeting_decode_audio_file(file_path, &pcm, &total) || !pcm || total == 0u) {
        fprintf(stderr, "rosie-meeting: failed to decode '%s' (ensure WAV or ffmpeg installed).\n", file_path);
        free(pcm);
        return 1;
    }

    char *vault_dir = rosie_meeting_vault_dir(cfg);
    const char *tpl = (template_name && *template_name) ? template_name
                      : (cfg->meeting_template ? cfg->meeting_template : "lecture");
    RosieMeetingRecord rec = {0};
    if (!rosie_meeting_create(vault_dir, ROSIE_MEETING_SYSTEM, tpl, false, &rec)) {
        free(vault_dir);
        free(pcm);
        return 1;
    }

    const char *base = strrchr(file_path, '/');
    base = base ? (base + 1) : file_path;
    free(rec.title);
    rec.title = rosie_strdup(base);

    RosieTrackChunker chunker;
    rosie_track_chunker_init(&chunker);

    /* Reuse engine's neural ONNX encoder + persistent voiceprint vault (or init standalone!) */
    RosieSpeakerEncoder *owned_enc = (eng_opt && eng_opt->spk_enc) ? NULL : rosie_spk_encoder_new(NULL);
    RosieSpeakerEncoder *enc = (eng_opt && eng_opt->spk_enc) ? eng_opt->spk_enc : owned_enc;
    RosieSpeakerVault vault;
    rosie_spk_vault_init(&vault);
    char *vpath = rosie_spk_vault_default_path();
    if (vpath) (void)rosie_spk_vault_load(&vault, vpath);

    const RosieSpeakerProfile *file_own = rosie_spk_vault_find_owner(&vault, NULL);
    RosieSpkSession spk_sess;
    rosie_spk_session_init(&spk_sess, rosie_spk_encoder_backend_name(enc), rosie_spk_encoder_dim(enc),
                           (file_own && file_own->name[0]) ? file_own->name : "You");

    char *sys_p = rosie_llm_build_audio_dictation_prompt(cfg, "auto", "prose");
    atomic_bool local_cancel = ATOMIC_VAR_INIT(false);
    atomic_bool *cancel_ptr = eng_opt ? &eng_opt->cancel_llm : &local_cancel;
    char prev_tail[160] = "";

    const size_t step = 1600u; /* 100 ms blocks */
    int64_t total_ms = (int64_t)((total * 1000u) / ROSIE_MEETING_SR);
    if (!eng_opt) {
        printf("Transcribing %.1f s locally (ASR=Gemma4, Speaker=%s, %zu enrolled profiles)...\n",
               (double)total_ms / 1000.0, rosie_spk_encoder_backend_name(enc), vault.count);
    }

    RosieMomentWatcher file_mw;
    rosie_moment_watcher_init(&file_mw);
    for (size_t off = 0u; off < total && !atomic_load(cancel_ptr); off += step) {
        size_t take = (total - off < step) ? (total - off) : step;
        int64_t cur_ms = (int64_t)((off * 1000u) / ROSIE_MEETING_SR);
        float *cpcm = NULL;
        size_t clen = 0u;
        int64_t cms = 0;
        if (rosie_track_chunker_feed(&chunker, pcm + off, take, cur_ms, false, &cpcm, &clen, &cms)) {
            process_file_chunk_subturns(cfg, vault_dir, &rec, enc, &spk_sess, &vault, &file_mw,
                                        sys_p, prev_tail, sizeof(prev_tail), cpcm, clen, cms,
                                        eng_opt != NULL, cancel_ptr);
            free(cpcm);
        }
    }

    float *tail = NULL;
    size_t tlen = 0u;
    int64_t tms = 0;
    if (!atomic_load(cancel_ptr) && rosie_track_chunker_flush(&chunker, &tail, &tlen, &tms)) {
        process_file_chunk_subturns(cfg, vault_dir, &rec, enc, &spk_sess, &vault, &file_mw,
                                    sys_p, prev_tail, sizeof(prev_tail), tail, tlen, tms,
                                    eng_opt != NULL, cancel_ptr);
        free(tail);
    }

    /* Retroactive global AHC re-clustering + continuous voiceprint adaptation across the file! */
    if (cfg->meeting_diarize) {
        if (rosie_spk_session_recluster(&spk_sess, &vault) > 0u) {
            for (size_t i = 0u; i < spk_sess.count; i++) {
                const RosieSpkObs *o = &spk_sess.obs[i];
                if (!o->is_you && o->seg_idx < rec.segments.len) {
                    (void)rosie_meeting_relabel_segment(vault_dir, &rec, o->seg_idx, o->label);
                }
            }
        }
        size_t adapted = rosie_spk_session_adapt_vault(&spk_sess, &vault, vpath);
        if (adapted > 0u) {
            fprintf(stderr, "rosie-speaker: auto-adapted %zu voiceprint prototype(s) from file\n", adapted);
            if (eng_opt && vpath) {
                g_mutex_lock(&eng_opt->lock);
                (void)rosie_spk_vault_load(&eng_opt->spk_vault, vpath);
                g_mutex_unlock(&eng_opt->lock);
            }
        }
    }

    rec.duration_ms = total_ms;
    free(sys_p);
    rosie_track_chunker_clear(&chunker);
    rosie_spk_session_clear(&spk_sess);
    rosie_spk_vault_clear(&vault);
    free(vpath);
    rosie_spk_encoder_free(owned_enc);
    free(pcm);

    /* Never pollute the Vault with empty 00:00 ghost meetings from pure-silence/unvoiced files! */
    if (rec.segments.len == 0u) {
        fprintf(stderr, "rosie-meeting: no speech detected in '%s'\n", file_path);
        if (rec.id) (void)rosie_meeting_delete(vault_dir, rec.id);
        rosie_meeting_record_clear(&rec);
        free(vault_dir);
        return 1;
    }

    if (!rosie_str_ieq(tpl, "raw")) {
        char *sum_s = rosie_meeting_build_summary_system(cfg, tpl);
        char *sum_u = rosie_meeting_build_summary_user(&rec);
        char *raw   = infer_text_smart(eng_opt, cfg, sum_s, sum_u, 896);
        free(sum_s);
        free(sum_u);
        if (raw) {
            char *t = NULL, *s = NULL, *a = NULL;
            rosie_meeting_parse_summary_output(raw, &t, &s, &a);
            free(raw);
            rosie_meeting_set_summary(vault_dir, &rec, tpl, t, s, a);
            free(t); free(s); free(a);
        } else {
            rosie_meeting_export_markdown(vault_dir, &rec);
        }
    } else {
        rosie_meeting_export_markdown(vault_dir, &rec);
    }

    if (out_id_buf && out_id_cap > 0u && rec.id) rosie_strlcpy(out_id_buf, rec.id, out_id_cap);
    if (!eng_opt) {
        char *md_path = rosie_meeting_md_path(vault_dir, rec.id);
        printf("\nSaved to Vault: %s\n", md_path ? md_path : rec.id);
        free(md_path);
    }
    rosie_meeting_record_clear(&rec);
    free(vault_dir);
    return 0;
}

int vox_meeting_transcribe_file(const VoxConfig *cfg, const char *file_path, const char *template_name) {
    return transcribe_file_internal(NULL, cfg, file_path, template_name, NULL, 0u);
}

/* =========================================================================
 * Warm Daemon RPC (CLI `transcribe` & Vault `Ask`/`Resummarize` reuse warm GPU!)
 * ========================================================================= */

static char *meeting_rpc_dir(void) {
    char *rt = rosie_user_runtime_dir();
    if (rt && *rt) {
        char *dir = rosie_fs_join(rt, "rosie");
        free(rt);
        if (dir) {
            (void)rosie_fs_mkdir_p(dir);
            (void)chmod(dir, 0700);
        }
        return dir;
    }
    free(rt);
    char *fb = rosie_asprintf("/tmp/rosie-%lu", (unsigned long)getuid());
    if (!fb) return NULL;
    (void)mkdir(fb, 0700);
    struct stat st;
    if (lstat(fb, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid()) {
        free(fb);
        return NULL;
    }
    (void)chmod(fb, 0700);
    return fb;
}

static char *meeting_rpc_out_path(void) {
    char *dir = meeting_rpc_dir();
    if (!dir) return NULL;
    char *p = rosie_fs_join(dir, "meeting_rpc_out.txt");
    free(dir);
    return p;
}

static bool meeting_daemon_is_alive(void) {
    char *spath = vox_meeting_status_path();
    bool exists = spath && rosie_fs_exists(spath);
    free(spath);
    return exists;
}

static char *meeting_rpc_lock_path(void) {
    char *dir = meeting_rpc_dir();
    if (!dir) return NULL;
    char *p = rosie_fs_join(dir, "meeting_rpc.lock");
    free(dir);
    return p;
}

static char *send_meeting_rpc_and_wait(const char *payload, int max_secs) {
    if (!payload || !*payload || !meeting_daemon_is_alive()) return NULL;
    char *outp = meeting_rpc_out_path();
    char *lckp = meeting_rpc_lock_path();
    if (!outp || !lckp) { free(outp); free(lckp); return NULL; }

    /* Serialize concurrent CLI/Vault RPC clients cleanly via flock() so parallel callers
     * NEVER overwrite each other's `meeting.cmd` or `meeting_rpc_out.txt`! */
    char *ldir = rosie_fs_dirname(lckp);
    if (ldir) { (void)rosie_fs_mkdir_p(ldir); (void)chmod(ldir, 0700); free(ldir); }
    int lfd = open(lckp, O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
    free(lckp);
    if (lfd >= 0) {
        while (flock(lfd, LOCK_EX) < 0 && errno == EINTR) {}
    }

    (void)rosie_fs_unlink(outp);

    VoxPaths p = {0};
    vox_paths_init(&p);
    bool sent = vox_write_atomic(p.meeting_cmd, payload);
    vox_paths_clear(&p);
    char *res = NULL;
    if (sent) {
        for (int i = 0; i < max_secs * 10; i++) {
            if (rosie_fs_exists(outp)) {
                res = rosie_fs_read_file(outp, NULL);
                (void)rosie_fs_unlink(outp);
                break;
            }
            rosie_sleep_ms(100);
        }
    }
    if (lfd >= 0) {
        while (flock(lfd, LOCK_UN) < 0 && errno == EINTR) {}
        close(lfd);
    }
    free(outp);
    return res;
}

int vox_meeting_rpc_transcribe_via_daemon(const char *file_path, const char *tpl_opt,
                                          char *out_buf, size_t out_cap) {
    if (!file_path || !*file_path) return -1;
    char *cmd = rosie_asprintf("rpc-transcribe %s|%s", (tpl_opt && *tpl_opt) ? tpl_opt : "", file_path);
    if (!cmd) return 0;
    char *res = send_meeting_rpc_and_wait(cmd, 180);
    free(cmd);
    if (!res) return 0; /* Daemon offline / unreachable */
    if (strncmp(res, "OK ", 3) == 0) {
        if (out_buf && out_cap > 0u) {
            rosie_strlcpy(out_buf, res + 3, out_cap);
            rosie_str_trim_inplace(out_buf);
        }
        free(res);
        return 1;
    }
    if (out_buf && out_cap > 0u) {
        const char *msg = (strncmp(res, "ERR ", 4) == 0) ? (res + 4) : res;
        rosie_strlcpy(out_buf, msg, out_cap);
        rosie_str_trim_inplace(out_buf);
    }
    free(res);
    return -1; /* Daemon responded cleanly with an error (e.g. missing file or pure silence) */
}

char *vox_meeting_rpc_vault_ask_via_daemon(const char *meeting_id, const char *question) {
    if (!meeting_id || !*meeting_id || !question || !*question) return NULL;
    char *cmd = rosie_asprintf("rpc-vault-ask %s|%s", meeting_id, question);
    if (!cmd) return NULL;
    char *res = send_meeting_rpc_and_wait(cmd, 60);
    free(cmd);
    if (!res) return NULL;
    if (strncmp(res, "OK ", 3) == 0) {
        char *ans = rosie_strdup(res + 3);
        free(res);
        return ans;
    }
    free(res);
    return NULL;
}

bool vox_meeting_rpc_vault_resummarize_via_daemon(const char *meeting_id, const char *tpl) {
    if (!meeting_id || !*meeting_id) return false;
    char *cmd = rosie_asprintf("rpc-vault-resum %s|%s", meeting_id, (tpl && *tpl) ? tpl : "general");
    if (!cmd) return false;
    char *res = send_meeting_rpc_and_wait(cmd, 90);
    free(cmd);
    if (!res) return false;
    bool ok = strncmp(res, "OK", 2) == 0;
    free(res);
    return ok;
}

typedef struct {
    VoxMeetingEngine *eng;
    AuxThreadEntry   *slot;
    char             *cmd;
    char             *arg;
} RpcJob;

static gpointer rpc_worker_thread(gpointer data) {
    RpcJob *rj = (RpcJob *)data;
    VoxMeetingEngine *eng = rj->eng;
    AuxThreadEntry *slot = rj->slot;
    WorkerCfgSnap snap;
    g_mutex_lock(&eng->lock);
    worker_cfg_snap_init(&snap, eng);
    g_mutex_unlock(&eng->lock);

    char *outp = meeting_rpc_out_path();
    char *reply = NULL;

    if (atomic_load(&eng->stop_worker)) {
        reply = rosie_strdup("ERR shutting down");
    } else if (rosie_str_ieq(rj->cmd, "rpc-transcribe") && rj->arg) {
        const char *bar = strchr(rj->arg, '|');
        char tpl[64] = "";
        const char *fpath = rj->arg;
        if (bar) {
            size_t tl = (size_t)(bar - rj->arg);
            if (tl >= sizeof(tpl)) tl = sizeof(tpl) - 1u;
            memcpy(tpl, rj->arg, tl);
            tpl[tl] = '\0';
            fpath = bar + 1;
        }
        char new_id[64] = "";
        int rc = transcribe_file_internal(eng, &snap.cfg, fpath, tpl[0] ? tpl : NULL, new_id, sizeof(new_id));
        if (rc == 0 && new_id[0]) {
            char *mdp = rosie_meeting_md_path(snap.vault_dir, new_id);
            reply = rosie_asprintf("OK %s", mdp ? mdp : new_id);
            free(mdp);
        } else {
            reply = rosie_strdup("ERR transcribe failed");
        }
    } else if (rosie_str_ieq(rj->cmd, "rpc-vault-ask") && rj->arg) {
        const char *bar = strchr(rj->arg, '|');
        if (bar) {
            char mid[64] = "";
            size_t ml = (size_t)(bar - rj->arg);
            if (ml >= sizeof(mid)) ml = sizeof(mid) - 1u;
            memcpy(mid, rj->arg, ml);
            mid[ml] = '\0';
            const char *q = bar + 1;
            RosieMeetingRecord rec;
            rosie_meeting_record_init(&rec);
            if (rosie_meeting_load(snap.vault_dir, mid, &rec)) {
                char *sp = rosie_meeting_build_qa_system();
                char *up = rosie_meeting_build_qa_user(&rec, q, 0);
                char *ans = infer_text_smart(eng, &snap.cfg, sp, up, 384);
                free(sp); free(up);
                reply = ans ? rosie_asprintf("OK %s", ans) : rosie_strdup("ERR empty answer");
                free(ans);
            } else {
                reply = rosie_strdup("ERR meeting not found");
            }
            rosie_meeting_record_clear(&rec);
        }
    } else if (rosie_str_ieq(rj->cmd, "rpc-vault-resum") && rj->arg) {
        const char *bar = strchr(rj->arg, '|');
        if (bar) {
            char mid[64] = "";
            size_t ml = (size_t)(bar - rj->arg);
            if (ml >= sizeof(mid)) ml = sizeof(mid) - 1u;
            memcpy(mid, rj->arg, ml);
            mid[ml] = '\0';
            const char *tpl = bar[1] ? (bar + 1) : "general";
            RosieMeetingRecord rec;
            rosie_meeting_record_init(&rec);
            if (rosie_meeting_load(snap.vault_dir, mid, &rec)) {
                char *sp = rosie_meeting_build_summary_system(&snap.cfg, tpl);
                char *up = rosie_meeting_build_summary_user(&rec);
                char *raw = infer_text_smart(eng, &snap.cfg, sp, up, 896);
                free(sp); free(up);
                if (raw) {
                    char *t = NULL, *s = NULL, *a = NULL;
                    rosie_meeting_parse_summary_output(raw, &t, &s, &a);
                    free(raw);
                    bool ok = rosie_meeting_set_summary(snap.vault_dir, &rec, tpl, t, s, a);
                    free(t); free(s); free(a);
                    reply = rosie_strdup(ok ? "OK" : "ERR save failed");
                } else {
                    reply = rosie_strdup("ERR llm failed");
                }
            } else {
                reply = rosie_strdup("ERR meeting not found");
            }
            rosie_meeting_record_clear(&rec);
        }
    }

    if (outp) {
        const char *out_txt = reply ? reply : "ERR invalid rpc";
        (void)rosie_fs_write_atomic_mode(outp, out_txt, strlen(out_txt), 0600u);
        free(outp);
    }
    free(reply);
    worker_cfg_snap_clear(&snap);
    free(rj->cmd);
    free(rj->arg);
    free(rj);
    if (slot) atomic_store_explicit(&slot->done, true, memory_order_release);
    return NULL;
}

void vox_meeting_handle_rpc(VoxMeetingEngine *eng, const char *rpc_cmd, const char *arg) {
    if (!eng || !rpc_cmd || !*rpc_cmd || atomic_load(&eng->stop_worker)) return;
    RpcJob *rj = (RpcJob *)calloc(1u, sizeof(RpcJob));
    AuxThreadEntry *slot = (AuxThreadEntry *)calloc(1u, sizeof(AuxThreadEntry));
    if (!rj || !slot) { free(rj); free(slot); return; }
    atomic_init(&slot->done, false);
    rj->eng  = eng;
    rj->slot = slot;
    rj->cmd  = rosie_strdup(rpc_cmd);
    rj->arg  = arg ? rosie_strdup(arg) : NULL;

    /* C-12: Track joinable thread in `eng->aux_threads` (zero detached UAF threads!). */
    g_mutex_lock(&eng->aux_mu);
    prune_aux_threads_locked(eng);
    if (!eng->aux_threads || atomic_load(&eng->stop_worker)) {
        g_mutex_unlock(&eng->aux_mu);
        free(rj->cmd); free(rj->arg); free(rj); free(slot);
        return;
    }
    slot->thread = g_thread_new("rosie-mtg-rpc", rpc_worker_thread, rj);
    if (slot->thread) {
        g_ptr_array_add(eng->aux_threads, slot);
    } else {
        free(rj->cmd); free(rj->arg); free(rj); free(slot);
    }
    g_mutex_unlock(&eng->aux_mu);
}

typedef struct {
    VoxMeetingEngine *eng;
    AuxThreadEntry   *slot;
    char             *file_path;
    char             *template_name;
    VoxMeetingDoneCb  done_cb;
    void             *done_userdata;
} AsyncFileJob;

static gpointer async_file_transcribe_thread(gpointer data) {
    AsyncFileJob *fj = (AsyncFileJob *)data;
    VoxMeetingEngine *eng = fj->eng;
    AuxThreadEntry *slot = fj->slot;

    WorkerCfgSnap snap;
    g_mutex_lock(&eng->lock);
    worker_cfg_snap_init(&snap, eng);
    eng->summarizing = true;
    set_flash_locked(eng, "Transcribing file…", 600000);
    g_mutex_unlock(&eng->lock);

    const char *tpl = (fj->template_name && *fj->template_name) ? fj->template_name
                      : (snap.cfg.meeting_template ? snap.cfg.meeting_template : "lecture");
    char new_id[64] = "";
    int rc = atomic_load(&eng->stop_worker)
           ? 1
           : transcribe_file_internal(eng, &snap.cfg, fj->file_path, tpl, new_id, sizeof(new_id));

    FinishDispatch *disp = NULL;
    if (rc == 0 && !atomic_load(&eng->stop_worker) && fj->done_cb && new_id[0]) {
        RosieMeetingRecord rec;
        rosie_meeting_record_init(&rec);
        (void)rosie_meeting_load(snap.vault_dir, new_id, &rec);
        disp = (FinishDispatch *)calloc(1u, sizeof(FinishDispatch));
        if (disp) {
            disp->cb       = fj->done_cb;
            disp->userdata = fj->done_userdata;
            disp->id       = rosie_strdup(new_id);
            disp->title    = rosie_strdup(rec.title ? rec.title : "Transcribed File");
            disp->md_path  = rosie_meeting_md_path(snap.vault_dir, new_id);
        }
        rosie_meeting_record_clear(&rec);
    }

    g_mutex_lock(&eng->lock);
    eng->summarizing = false;
    set_flash_locked(eng, rc == 0 ? "File saved to Vault" : "File decode failed", 3400);
    write_status_json_locked(eng);
    g_mutex_unlock(&eng->lock);

    if (!atomic_load(&eng->stop_worker)) {
        play_sfx(&snap.cfg, rc == 0 ? ROSIE_SFX_SENT : ROSIE_SFX_CANCEL);
        if (disp) g_idle_add_full(G_PRIORITY_DEFAULT, finish_dispatch_main, disp, NULL);
    } else if (disp) {
        free(disp->id); free(disp->title); free(disp->md_path); free(disp);
    }

    worker_cfg_snap_clear(&snap);
    free(fj->file_path);
    free(fj->template_name);
    free(fj);
    if (slot) atomic_store_explicit(&slot->done, true, memory_order_release);
    return NULL;
}

void vox_meeting_transcribe_file_async(
    VoxMeetingEngine *eng,
    const char       *file_path,
    const char       *template_name,
    VoxMeetingDoneCb  on_done,
    void             *userdata
) {
    if (!eng || !file_path || !*file_path || atomic_load(&eng->stop_worker)) return;
    AsyncFileJob *fj = (AsyncFileJob *)calloc(1u, sizeof(AsyncFileJob));
    AuxThreadEntry *slot = (AuxThreadEntry *)calloc(1u, sizeof(AuxThreadEntry));
    if (!fj || !slot) { free(fj); free(slot); return; }
    atomic_init(&slot->done, false);
    fj->eng           = eng;
    fj->slot          = slot;
    fj->file_path     = rosie_strdup(file_path);
    fj->template_name = template_name ? rosie_strdup(template_name) : NULL;
    fj->done_cb       = on_done;
    fj->done_userdata = userdata;

    /* C-12: Track joinable thread in `eng->aux_threads` (zero detached UAF threads!). */
    g_mutex_lock(&eng->aux_mu);
    prune_aux_threads_locked(eng);
    if (!eng->aux_threads || atomic_load(&eng->stop_worker)) {
        g_mutex_unlock(&eng->aux_mu);
        free(fj->file_path); free(fj->template_name); free(fj); free(slot);
        return;
    }
    slot->thread = g_thread_new("rosie-file-asr", async_file_transcribe_thread, fj);
    if (slot->thread) {
        g_ptr_array_add(eng->aux_threads, slot);
    } else {
        free(fj->file_path); free(fj->template_name); free(fj); free(slot);
    }
    g_mutex_unlock(&eng->aux_mu);
}
